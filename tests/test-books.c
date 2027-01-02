/*
 * test-books.c - the Books module with a real database: off until switched
 * on, adding a book by ISBN and twice, a book that is not out yet, the
 * books kept while the module is off, and a book's search, its grab and
 * the scheduler
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): A fresh installation; Switched off with books;
 * Added by ISBN; Twice; Not out yet; EPUB before MOBI; A format the profile
 * does not take; A pack; Another book of the same author; Another author;
 * Pacing; Twenty searches; Nothing acceptable; and of stage 1c, the import
 * of a book: The right book; Another book; Locked by DRM; A hostile file;
 * Filed; A name that is taken; A MOBI file; and of the review of stage 1c,
 * an ISBN with an X inside thirteen characters, a placed file whose link
 * fails, a file linked to the book while its import runs, a language Axis
 * does not know, and a run taken up after a crash that cannot read its file
 * again (/books/import/isbn-x, link-fails, one-file, language and
 * relink-keeps); and of stage 2, the hand-over to an ingest folder: Handed
 * over; A crash before the rename (and after it); Taken; Not taken (and
 * "Take it back"); the folder missing, not writable, a link, a name taken
 * there, no room; a second hand-over of the same book; and the ingest
 * folder on another filesystem than the download (a tmpfs in a namespace
 * of the test's own); and of the review of stage 2, "Take it back" twice
 * at once, during the watch, cut short after its move, and of a file with
 * other content; a copy that is not the checked file; the download's file
 * gone; an ingest folder removed; an ingest folder in Axis's own folders; a
 * check with no SHA-256; the file taken the moment it has its name; a run
 * that cannot look at its work area; the folder's kind changed as an
 * import began; and what is found in the work area (/books/handover/
 * take-back-twice to work-area).  Open Library is a stand-in on loopback
 * (tests/axis-test-books.h), the indexer a Newznab stand-in that offers a
 * book search (tests/axis-test-newznab.h), the download client a fake
 * (tests/axis-test-download.h), and the downloaded book files are seeds of
 * the fuzz corpus (tests/fuzz/corpus/fuzz-book-*) or EPUBs the test makes
 * (epub_saying()), made-up books.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <sched.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-browse.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-newznab.h"
#include "axis-test-strand.h"
#include "core/axis-region.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-newznab.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-private.h"
#include "library/axis-library.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"

#define WAIT 5000
#define NZB_KEY "fixture-key-books-7d21"

typedef struct
{
	AxisTestLibrary     *t;
	gchar               *disk;
	gint64               volume_id;
	AxisDataDir         *data;
	AxisSettings        *settings;
	AxisMeta            *meta;
	AxisTestOpenLibrary *ol;
	AxisBooks           *books;
	AxisModuleRegistry  *registry;
	AxisIndexers        *indexers;
	AxisDownloads       *downloads;
	AxisTestNewznab     *nzb;
	AxisTestDownloadFake *fake;
	gint64               client_id;
	AxisProbe           *probe;
	AxisImport          *import;
	gboolean             mapped;
} Fixture;

static AxisModuleInfo meta_stand_in;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(8);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->ol = axis_test_openlibrary_new();
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->ol->info, &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_newznab_kind(), &error));
	{
		AxisIndexerTuning indexer_tuning;

		memset(&indexer_tuning, 0, sizeof(indexer_tuning));
		indexer_tuning.request_timeout_ms = 3000;
		indexer_tuning.wait_ms = 5000;
		axis_indexers_set_tuning(fx->indexers, &indexer_tuning);
	}
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	{
		AxisDownloadTuning download_tuning;

		memset(&download_tuning, 0, sizeof(download_tuning));
		download_tuning.request_timeout_ms = 1500;
		axis_downloads_set_tuning(fx->downloads, &download_tuning);
	}
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	/* The import of books (stage 1c), writing allowed (the default is
	 * read-only). */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	axis_books_set_import(fx->books, fx->import);

	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	/* Region and language, which a format profile with no languages follows
	 * (add-region-rule). */
	if (g_strcmp0(data, "region") == 0)
		g_assert_true(axis_module_registry_register(fx->registry, axis_region_get_module(), NULL, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_INDEXER_MODULE_ID, axis_indexers_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_DOWNLOAD_MODULE_ID, axis_downloads_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_books_stop(fx->books);
	axis_module_registry_stop_all(fx->registry);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_books_unref(fx->books);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_test_newznab_free(fx->nzb);
	axis_test_download_fake_free(fx->fake);
	axis_meta_unref(fx->meta);
	axis_test_openlibrary_free(fx->ol);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

static gint64
query_int(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

static void
switch_on(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);
}

/* The work of @isbn, as the Add form finds it. */
static gint64
find_isbn(
	Fixture     *fx,
	const gchar *isbn
){
	AxisMetaSearchAnswer answer;
	g_autoptr(GError) error = NULL;
	gint64 id;

	g_assert_true(axis_meta_find(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, isbn, WAIT,
		&answer, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(answer.titles->len, ==, 1);
	id = ((const AxisMetaTitle *)g_ptr_array_index(answer.titles, 0))->id;
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpint(id, >, 0);
	return id;
}

static gint64
add(
	Fixture *fx,
	gint64   title_id
){
	AxisBooksAdd spec;
	g_autoptr(GError) error = NULL;
	gint64 book = 0;

	memset(&spec, 0, sizeof(spec));
	spec.title_id = title_id;
	spec.monitored = TRUE;
	g_assert_true(axis_books_add(fx->books, &spec, "root", &book, &error));
	g_assert_no_error(error);
	g_assert_cmpint(book, >, 0);
	return book;
}

/* Spec (books): A fresh installation.  The module is off; Open Library is
 * not asked, and its settings are there to be set. */
static void
test_off_by_default(Fixture *fx, gconstpointer data)
{
	AxisMetaSearchAnswer answer;
	g_autoptr(GError) error = NULL;

	g_assert_false(axis_module_registry_is_enabled(fx->registry, AXIS_BOOKS_MODULE_ID));
	g_assert_false(axis_meta_search(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, "saltmere", 0, WAIT, &answer,
		&error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "Books module is off"));
	g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, 0);
	g_assert_nonnull(axis_settings_lookup(fx->settings, AXIS_BOOKS_SETTING_CONTACT, NULL));
	g_clear_error(&error);
	/* A contact must be an address. */
	g_assert_false(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_CONTACT, "not an address", &error));
	g_clear_error(&error);

	switch_on(fx);
	g_assert_true(axis_meta_search(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, "saltmere", 0, WAIT, &answer,
		&error));
	g_assert_no_error(error);
	g_assert_cmpuint(answer.titles->len, ==, 3);
	axis_meta_search_answer_clear(&answer);
	/* The project's client id is built in; a setting replaces it. */
	{
		g_autofree gchar *built_in = axis_books_hardcover_client_id(fx->books);
		g_autofree gchar *client = NULL;

		g_assert_cmpstr(built_in, ==, AXIS_BOOKS_HARDCOVER_CLIENT_ID);
		g_assert_true(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_HARDCOVER_CLIENT, "made-up-client",
			&error));
		client = axis_books_hardcover_client_id(fx->books);
		g_assert_cmpstr(client, ==, "made-up-client");
		/* A client id goes in a request: no space, no quote. */
		g_assert_false(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_HARDCOVER_CLIENT, "made up", &error));
		g_clear_error(&error);
	}
}

/* A build that blanks the built-in client id has no Hardcover client
 * unless one is set. */
static void
test_client_id(void)
{
	g_autofree gchar *none = axis_books_hardcover_client_choose(NULL, "");
	g_autofree gchar *unset = axis_books_hardcover_client_choose("", "");
	g_autofree gchar *set = axis_books_hardcover_client_choose("made-up-client", "");
	g_autofree gchar *built_in = axis_books_hardcover_client_choose("", "built-in-client");
	g_autofree gchar *both = axis_books_hardcover_client_choose("made-up-client", "built-in-client");

	g_assert_null(none);
	g_assert_null(unset);
	g_assert_cmpstr(set, ==, "made-up-client");
	g_assert_cmpstr(built_in, ==, "built-in-client");
	g_assert_cmpstr(both, ==, "made-up-client");
	g_assert_cmpstr(AXIS_BOOKS_HARDCOVER_SCOPE, ==, "read:catalog");
}

/* Spec (books): Switched off with books.  The books and their history stay,
 * nothing of them is asked of Open Library, and they are there again when
 * it is switched on. */
static void
test_switched_off_keeps(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) listed = NULL;
	AxisMetaRefreshReport report;
	gint64 book;

	switch_on(fx);
	book = add(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	axis_test_plex_reset_requests(fx->ol->api);
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET detail_fetched_at = now() - interval '400 days',"
		" fetched_at = now() - interval '400 days'");
	g_assert_true(axis_meta_run_refresh(fx->meta, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_edition"), ==, 3);

	switch_on(fx);
	g_assert_true(axis_books_list(fx->books, NULL, &listed, &error));
	g_assert_cmpuint(listed->len, ==, 1);
	g_assert_cmpint(((const AxisBookFacts *)g_ptr_array_index(listed, 0))->id, ==, book);
	/* On again, its record is refreshed as before. */
	g_assert_true(axis_meta_run_refresh(fx->meta, NULL, &report, &error));
	g_assert_cmpuint(report.titles, ==, 1);
}

/* Spec (books): Added by ISBN.  The work of the paperback is managed, and
 * the paperback is among its editions; the history says who added it. */
static void
test_by_isbn(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autoptr(GPtrArray) events = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *sql = NULL;
	gint64 book;

	switch_on(fx);
	book = add(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_nonnull(facts);
	g_assert_cmpstr(facts->title, ==, "The Saltmere Ledger");
	g_assert_cmpstr(facts->subtitle, ==, "A Novel");
	g_assert_cmpstr(facts->authors, ==, "Ann Example");
	g_assert_cmpstr(facts->published, ==, "2019-03-01");
	g_assert_cmpint(facts->precision, ==, AXIS_META_DATE_MONTH);
	g_assert_cmpstr(facts->profile, ==, "Ebook, EPUB first");
	g_assert_cmpint(facts->root_id, ==, 0);
	g_assert_null(facts->root);
	g_assert_cmpstr(facts->added_by, ==, "root");
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_WANTED);
	sql = g_strdup_printf("SELECT count(*) FROM meta_book_edition WHERE isbn13 = '" AXIS_TEST_BOOKS_PAPERBACK "'"
		" AND title_id = %" G_GINT64_FORMAT, facts->title_id);
	g_assert_cmpint(query_int(fx, sql), ==, 1);
	g_assert_true(axis_books_history(fx->books, book, 0, 10, &events, &error));
	g_assert_cmpuint(events->len, ==, 1);
	g_assert_cmpstr(((const AxisBookEvent *)g_ptr_array_index(events, 0))->kind, ==, "added");
	g_assert_cmpstr(((const AxisBookEvent *)g_ptr_array_index(events, 0))->title, ==,
		"The Saltmere Ledger by Ann Example");

	/* A folder that is not one for Books is refused; one for Books is taken. */
	{
		gint64 films = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "films", AXIS_MEDIA_MOVIES);
		gint64 shelf = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
		g_autoptr(AxisBookFacts) after = NULL;

		g_assert_false(axis_books_edit(fx->books, book, facts->profile_id, films, TRUE, "root", &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_true(axis_books_edit(fx->books, book, facts->profile_id, shelf, FALSE, "root", &error));
		g_assert_no_error(error);
		g_assert_true(axis_books_get(fx->books, book, &after, &error));
		g_assert_cmpint(after->root_id, ==, shelf);
		g_assert_cmpint(axis_book_derive(after, NULL), ==, AXIS_BOOK_NOT_MONITORED);
	}
	/* Something that is not a book is refused. */
	{
		AxisBooksAdd spec;
		gint64 other = 0;

		axis_test_db_exec(fx->t->db, "INSERT INTO meta_title (kind, title, provider, provider_id) VALUES"
			" ('film', 'A Made-up Film', 'tmdb', '6001')");
		memset(&spec, 0, sizeof(spec));
		spec.title_id = query_int(fx, "SELECT id FROM meta_title WHERE kind = 'film'");
		g_assert_false(axis_books_add(fx->books, &spec, "root", &other, &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	}
}

/* Spec (books): Twice.  The same work, by the ISBN of another of its
 * editions, is refused, naming the book that is managed. */
static void
test_twice(Fixture *fx, gconstpointer data)
{
	AxisBooksAdd spec;
	g_autoptr(GError) error = NULL;
	gint64 book;
	gint64 again = 0;
	gint64 title;

	switch_on(fx);
	title = find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK);
	book = add(fx, title);
	/* The ebook's ISBN finds the same stored work. */
	g_assert_cmpint(find_isbn(fx, AXIS_TEST_BOOKS_EBOOK), ==, title);
	memset(&spec, 0, sizeof(spec));
	spec.title_id = title;
	spec.monitored = TRUE;
	g_assert_false(axis_books_add(fx->books, &spec, "root", &again, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXISTS);
	g_assert_cmpint(again, ==, book);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event"), ==, 1);
	/* And by its title, from a search. */
	{
		AxisMetaSearchAnswer answer;
		guint i;
		gint64 found = 0;

		g_clear_error(&error);
		g_assert_true(axis_meta_search(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, "saltmere", 0, WAIT, &answer,
			&error));
		for (i = 0; i < answer.titles->len; i++) {
			const AxisMetaTitle *one = g_ptr_array_index(answer.titles, i);

			if (g_strcmp0(one->provider_id, AXIS_TEST_BOOKS_WORK) == 0)
				found = one->id;
		}
		axis_meta_search_answer_clear(&answer);
		g_assert_cmpint(found, ==, title);
	}
	/* Removed: the work stays known, its history keeps its name. */
	g_assert_true(axis_books_remove(fx->books, book, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'removed' AND book_id IS NULL"),
		==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'book'"
		" AND provider_id = '" AXIS_TEST_BOOKS_WORK "'"), ==, 1);
}

/* Spec (books): Not out yet.  A book whose first publication is next month
 * is Not out yet, with the month. */
static void
test_not_out_yet(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *month = NULL;
	guint counts[AXIS_BOOK_N_STATES];
	gint64 book;

	switch_on(fx);
	book = add(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET release_date = (date_trunc('month', current_date)"
		" + interval '1 month')::date, date_precision = 'month', year = extract(year FROM current_date"
		" + interval '1 month') WHERE kind = 'book'");
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_true(facts->future);
	g_assert_cmpint(axis_book_derive(facts, &reason), ==, AXIS_BOOK_NOT_OUT_YET);
	month = axis_book_date_text(facts->published, facts->precision);
	g_assert_nonnull(month);
	g_assert_nonnull(strstr(reason, month));
	g_assert_nonnull(strstr(reason, "Nothing is searched for it before then."));
	g_assert_true(axis_books_count(fx->books, counts, &error));
	g_assert_cmpuint(counts[AXIS_BOOK_NOT_OUT_YET], ==, 1);
	g_assert_cmpuint(counts[AXIS_BOOK_WANTED], ==, 0);
}

static void
test_dates_in_words(void)
{
	g_autofree gchar *day = axis_book_date_text("2027-03-03", AXIS_META_DATE_DAY);
	g_autofree gchar *month = axis_book_date_text("2027-03-01", AXIS_META_DATE_MONTH);
	g_autofree gchar *year = axis_book_date_text("2027-01-01", AXIS_META_DATE_YEAR);
	g_autofree gchar *none = axis_book_date_text(NULL, AXIS_META_DATE_DAY);
	AxisBookState state;

	g_assert_cmpstr(day, ==, "March 3, 2027");
	g_assert_cmpstr(month, ==, "March 2027");
	g_assert_cmpstr(year, ==, "2027");
	g_assert_null(none);
	g_assert_true(axis_book_state_from_name("not_out_yet", &state));
	g_assert_cmpint(state, ==, AXIS_BOOK_NOT_OUT_YET);
	g_assert_true(axis_book_state_from_name("downloading", &state));
	g_assert_cmpint(state, ==, AXIS_BOOK_DOWNLOADING);
	g_assert_true(axis_book_state_from_name("in_library", &state));
	g_assert_cmpint(state, ==, AXIS_BOOK_IN_LIBRARY);
	g_assert_cmpstr(axis_book_state_label(AXIS_BOOK_IN_LIBRARY), ==, "In library");
	g_assert_true(axis_book_state_from_name("handed_over", &state));
	g_assert_cmpint(state, ==, AXIS_BOOK_HANDED_OVER);
	g_assert_cmpstr(axis_book_state_label(AXIS_BOOK_HANDED_OVER), ==, "Handed over");
	g_assert_false(axis_book_state_from_name("handed", &state));
	g_assert_cmpstr(axis_book_state_label(AXIS_BOOK_NOT_MONITORED), ==, "Not monitored");
	g_assert_cmpstr(axis_book_state_label(AXIS_BOOK_TO_IMPORT), ==, "To import");
	g_assert_cmpstr(axis_book_state_label(AXIS_BOOK_ATTENTION), ==, "Needs attention");
}

/* ── Searching ──────────────────────────────────────────────────── */

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	return axis_test_db_query(fx->t->db, sql);
}

/* Newznab's capabilities with a book search by author and title, and the
 * book categories. */
static const gchar book_caps[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<caps><limits max=\"100\" default=\"50\"/>"
	"<searching><search available=\"yes\" supportedParams=\"q\"/>"
	"<movie-search available=\"yes\" supportedParams=\"q,imdbid\"/>"
	"<book-search available=\"yes\" supportedParams=\"q,author,title\"/></searching>"
	"<categories><category id=\"2000\" name=\"Movies\"><subcat id=\"2040\" name=\"HD\"/></category>"
	"<category id=\"7000\" name=\"Books\"><subcat id=\"7010\" name=\"Mags\"/>"
	"<subcat id=\"7020\" name=\"Ebook\"/><subcat id=\"7030\" name=\"Comics\"/></category>"
	"</categories></caps>\n";

/* One ebook's <item>, @hours old. */
static gchar *
book_item(
	const gchar *title,
	const gchar *guid,
	gint         hours
){
	g_autoptr(GDateTime) now = g_date_time_new_now_utc();
	g_autoptr(GDateTime) then = g_date_time_add_hours(now, -hours);
	g_autofree gchar *date = g_date_time_format(then, "%a, %d %b %Y %H:%M:%S +0000");

	return g_strdup_printf("<item><title>%s</title><guid isPermaLink=\"true\">@ORIGIN@/details/%s</guid>"
		"<link>@FILES@@BASE@/api?t=get&amp;id=%s&amp;apikey=@KEY@</link><pubDate>%s</pubDate>"
		"<enclosure url=\"@FILES@@BASE@/api?t=get&amp;id=%s&amp;apikey=@KEY@\" length=\"2000000\""
		" type=\"application/x-nzb\"/><newznab:attr name=\"category\" value=\"7020\"/>"
		"<newznab:attr name=\"size\" value=\"2000000\"/></item>", title, guid, guid, date, guid);
}

/* An indexer that offers books, answering every search with @names (each
 * an hour older than the one before), and a Usenet client. */
static void
searchable(
	Fixture            *fx,
	const gchar *const *names
){
	g_autoptr(GString) items = g_string_new(NULL);
	g_autofree gchar *feed = NULL;
	g_autofree gchar *base = NULL;
	g_autofree gchar *client = NULL;
	g_autoptr(GError) error = NULL;
	AxisIndexerSourceSpec spec;
	AxisDownloadClientSpec client_spec;
	gint64 source_id = 0;
	guint i;

	fx->nzb = axis_test_newznab_new(NZB_KEY, FALSE, "");
	axis_test_newznab_set_caps(fx->nzb, book_caps);
	for (i = 0; names[i] != NULL; i++) {
		g_autofree gchar *guid = g_strdup_printf("b%u", i + 1);
		g_autofree gchar *item = book_item(names[i], guid, (gint)i + 1);

		g_string_append(items, item);
	}
	feed = axis_test_newznab_feed(items->str, 0, 0, 0, 0);
	axis_test_newznab_set_search(fx->nzb, NULL, feed);
	base = axis_test_newznab_base(fx->nzb);
	memset(&spec, 0, sizeof(spec));
	spec.name = "NewsOwl";
	spec.kind = AXIS_INDEXER_NEWZNAB_NAME;
	spec.address = base;
	spec.enabled = TRUE;
	spec.secret = NZB_KEY;
	g_assert_true(axis_indexers_save_source(fx->indexers, 0, &spec, &source_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_indexers_test_source(fx->indexers, source_id, NULL, &error));
	g_assert_no_error(error);

	fx->fake = axis_test_download_fake_new(AXIS_TEST_DOWNLOAD_PASSWORD);
	client = axis_test_download_fake_base(fx->fake);
	memset(&client_spec, 0, sizeof(client_spec));
	client_spec.name = "Usenet";
	client_spec.kind = "fixturenzb";
	client_spec.address = client;
	client_spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client_spec.enabled = TRUE;
	client_spec.secret = AXIS_TEST_DOWNLOAD_PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &client_spec, &fx->client_id, &error));
	g_assert_no_error(error);
}

/* A Books folder, and @title_id added with it, monitored. */
static gint64
add_with_folder(
	Fixture *fx,
	gint64   title_id
){
	gint64 root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
	AxisBooksAdd spec;
	g_autoptr(GError) error = NULL;
	gint64 book = 0;

	memset(&spec, 0, sizeof(spec));
	spec.title_id = title_id;
	spec.root_id = root;
	spec.monitored = TRUE;
	axis_books_add(fx->books, &spec, "root", &book, &error);
	g_assert_no_error(error);
	g_assert_cmpint(book, >, 0);
	return book;
}

/* "The Saltmere Ledger" by Ann Example, with a folder, on an indexer that
 * answers with @names. */
static gint64
saltmere(
	Fixture            *fx,
	const gchar *const *names
){
	switch_on(fx);
	searchable(fx, names);
	return add_with_folder(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
}

static AxisAcquireSearchReport
search(
	Fixture     *fx,
	gint64       book,
	const gchar *cause
){
	AxisAcquireSearchReport report;
	g_autoptr(GError) error = NULL;

	memset(&report, 0, sizeof(report));
	g_assert_true(axis_books_run_search(fx->books, book, cause, NULL, NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

/* The releases of the book's last automatic search. */
static GPtrArray *
releases(
	Fixture *fx,
	gint64   book
){
	AxisAcquireSearchInfo *info = NULL;
	g_autoptr(GError) error = NULL;
	GPtrArray *candidates = NULL;

	g_assert_true(axis_books_get_search(fx->books, book, FALSE, &info, &candidates, NULL, &error));
	g_assert_no_error(error);
	g_assert_nonnull(info);
	axis_acquire_search_info_free(info);
	return candidates;
}

static const AxisAcquireCandidate *
release_named(
	GPtrArray   *candidates,
	const gchar *name
){
	guint i;

	for (i = 0; i < candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(candidates, i);

		if (strcmp(c->name, name) == 0)
			return c;
	}
	g_error("no release %s", name);
	return NULL;
}

/* Whether @c has a reason of @code whose text holds @words. */
static gboolean
has_reason(
	const AxisAcquireCandidate *c,
	const gchar                *code,
	const gchar                *words
){
	guint i;

	for (i = 0; c->reasons != NULL && i < c->reasons->len; i++) {
		const AxisAcquireReason *r = g_ptr_array_index(c->reasons, i);

		if (g_strcmp0(r->code, code) == 0 && (words == NULL || (r->text != NULL && strstr(r->text, words) != NULL)))
			return TRUE;
	}
	return FALSE;
}

static AxisBookState
state_of(
	Fixture  *fx,
	gint64    book,
	gchar   **reason
){
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_nonnull(facts);
	/* (The list, which works the state out in the database, has the same.) */
	axis_test_browse_book_listed(fx->books, book, axis_book_derive(facts, NULL));
	return axis_book_derive(facts, reason);
}

#define EPUB "Ann Example - The Saltmere Ledger (2021) (epub)"
#define MOBI "Ann Example - The Saltmere Ledger (2021) (retail) (mobi)"
#define PDF "Ann Example - The Saltmere Ledger (2021) (pdf)"
#define PACK "Ann Example - Saltmere Cycle Books 1-4 (epub)"
#define OTHER_AUTHOR "Bo Sample - The Saltmere Ledger (2020) (epub)"

/* Spec (books): EPUB before MOBI.  Under "Ebook, EPUB first" the EPUB is
 * ranked first and grabbed, the retail MOBI second; the download is
 * followed, and once it has arrived the book is To import, its import
 * opened (and run by its job, which this test does not run: the tests of
 * the import below do), the download left where it is. */
static void
test_epub_before_mobi(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { MOBI, EPUB, NULL };
	g_autoptr(GPtrArray) found = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *grabbed = NULL;
	g_autofree gchar *kinds = NULL;
	g_autofree gchar *query = NULL;
	g_autofree gchar *place = NULL;
	g_autofree gchar *file = NULL;
	AxisAcquireSearchReport report;
	AxisAcquireFollowReport follow;
	AxisDownloadPollReport poll;
	const AxisAcquireCandidate *epub;
	const AxisAcquireCandidate *mobi;
	gint64 book;

	book = saltmere(fx, names);
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	/* Asked as a book, by author and title, in the ebook category. */
	query = axis_test_newznab_last_search(fx->nzb);
	g_assert_nonnull(strstr(query, "t=book&author=Ann%20Example&title=The%20Saltmere%20Ledger&cat=7020"));
	found = releases(fx, book);
	g_assert_cmpuint(found->len, ==, 2);
	epub = release_named(found, EPUB);
	mobi = release_named(found, MOBI);
	g_assert_true(epub->accepted);
	g_assert_true(mobi->accepted);
	g_assert_cmpuint(epub->rank, ==, 1);
	g_assert_cmpuint(mobi->rank, ==, 2);
	g_assert_cmpstr(epub->quality, ==, "epub");
	g_assert_cmpstr(mobi->quality, ==, "mobi");
	grabbed = q(fx, "SELECT release_name || '|' || quality FROM book_grab WHERE book_id = %" G_GINT64_FORMAT
		" AND closed_at IS NULL", book);
	g_assert_cmpstr(grabbed, ==, EPUB "|epub");
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_DOWNLOADING);
	/* A search again while it is in flight is skipped (an automatic one says
	 * nothing in the history). */
	{
		AxisAcquireSearchReport again = search(fx, book, "scheduled");

		g_assert_nonnull(again.skipped);
	}

	/* It arrives: To import, the grab open and marked completed, and the
	 * download where it is. */
	ref = q(fx, "SELECT d.client_ref FROM book_grab g JOIN download d ON d.id = g.download_id"
		" WHERE g.book_id = %" G_GINT64_FORMAT, book);
	g_assert_nonnull(ref);
	place = g_build_filename(fx->disk, "downloads", "complete", EPUB, NULL);
	file = g_build_filename(place, "The Saltmere Ledger.epub", NULL);
	g_assert_cmpint(g_mkdir_with_parents(place, 0755), ==, 0);
	g_assert_true(g_file_set_contents(file, "an ebook", -1, &error));
	g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->client_id, "/data/downloads", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set(fx->fake, ref, "completed", 2000000, "/data/downloads/complete/" EPUB, NULL);
	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->client_id, NULL, &poll, &error));
	g_assert_no_error(error);
	g_assert_true(axis_books_run_follow(fx->books, &follow, &error));
	g_assert_no_error(error);
	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_TO_IMPORT);
	g_assert_nonnull(strstr(reason, "has downloaded. Its import checks the file from inside and files it"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE module = 'books' AND state = 'waiting'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE closed_at IS NULL AND completed_at IS NOT NULL"),
		==, 1);
	/* Followed again: still there, nothing removed. */
	g_assert_true(axis_books_run_follow(fx->books, &follow, &error));
	g_assert_true(axis_test_download_fake_has(fx->fake, ref));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
	g_assert_true(g_file_test(file, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_TO_IMPORT);
	/* The scheduler leaves it alone. */
	{
		AxisBooksScheduleReport schedule;

		axis_test_db_exec(fx->t->db, "UPDATE book SET next_search_at = NULL");
		g_assert_true(axis_books_run_schedule(fx->books, &schedule, &error));
		g_assert_cmpuint(schedule.queued, ==, 0);
	}
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(kinds, ==, "added,searched,grabbed,completed");
	/* The download is the module's, which import by hand leaves out. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM download WHERE module = 'books' AND state = 'completed'"), ==,
		1);
	/* The client no longer has it: still To import, and the reason says so;
	 * nothing is searched by itself. */
	axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'gone' WHERE module = 'books'");
	g_free(reason);
	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_TO_IMPORT);
	g_assert_nonnull(strstr(reason, "its download client no longer has it"));
	{
		AxisBooksScheduleReport schedule;

		g_assert_true(axis_books_run_schedule(fx->books, &schedule, &error));
		g_assert_cmpuint(schedule.queued, ==, 0);
	}
}

/* Spec (books): A format the profile does not take.  A PDF under "Ebook,
 * EPUB first" is refused with the reason, and nothing is grabbed. */
static void
test_format_not_taken(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { PDF, NULL };
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *pdf;
	gint64 book;

	book = saltmere(fx, names);
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, book);
	pdf = release_named(found, PDF);
	g_assert_false(pdf->accepted);
	g_assert_false(pdf->safety);
	g_assert_cmpstr(pdf->quality, ==, "pdf");
	g_assert_true(has_reason(pdf, "book_format", "it is PDF, a format the profile does not take (it takes EPUB, AZW3 "
		"and MOBI)"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 0);
	/* Another profile takes it: "Ebook, any format". */
	{
		g_autoptr(GError) error = NULL;
		g_autoptr(AxisBookFacts) facts = NULL;
		gint64 any = query_int(fx, "SELECT id FROM book_profile WHERE name = 'Ebook, any format'");

		g_assert_true(axis_books_get(fx->books, book, &facts, &error));
		g_assert_true(axis_books_edit(fx->books, book, any, facts->root_id, TRUE, "root", &error));
		g_assert_no_error(error);
		report = search(fx, book, "manual");
		g_assert_cmpstr(report.outcome, ==, "grabbed");
	}
}

/* Spec (books): A pack.  A pack of several books is refused by a fixed rule
 * that a person may set aside by force. */
static void
test_pack(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { PACK, NULL };
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *pack;
	gint64 book;

	book = saltmere(fx, names);
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, book);
	pack = release_named(found, PACK);
	g_assert_false(pack->accepted);
	g_assert_true(pack->safety);
	g_assert_true(has_reason(pack, "book_pack", "a pack of several books"));
	g_assert_true(axis_acquire_force_allowed(pack, NULL));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 0);
}

/* "The Lanternwright" by Ann Example, stored as Open Library's, fresh. */
static gint64
lanternwright(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "WITH t AS (INSERT INTO meta_title (kind, title, provider, provider_id, year,"
		" fetched_at, detail_fetched_at) VALUES ('book', 'The Lanternwright', 'openlibrary', 'OL9000077W', 2018, now(),"
		" now()) RETURNING id), a AS (INSERT INTO meta_book_author (name) VALUES ('Ann Example') RETURNING id)"
		" INSERT INTO meta_book_credit (title_id, position, author_id, role) SELECT t.id, 0, a.id, 'author' FROM t, a");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_external_id (kind, scheme, value, title_id) SELECT 'book',"
		" 'openlibrary', 'OL9000077W', id FROM meta_title WHERE provider_id = 'OL9000077W'");
	return query_int(fx, "SELECT id FROM meta_title WHERE provider_id = 'OL9000077W'");
}

/* Spec (books): Another book of the same author.  A search for "The
 * Lanternwright" by Ann Example refuses "The Lanternwright's Daughter" as
 * another of her works. */
static void
test_same_author_other_book(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "Ann Example - The Lanternwright's Daughter (2019) (epub)", NULL };
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *other;
	gint64 book;

	switch_on(fx);
	searchable(fx, names);
	book = add_with_folder(fx, lanternwright(fx));
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, book);
	other = release_named(found, names[0]);
	g_assert_false(other->accepted);
	g_assert_true(other->safety);
	g_assert_cmpint(other->match, ==, AXIS_RELEASE_MATCH_NONE);
	g_assert_nonnull(strstr(other->match_text, "another of Ann Example's works"));
	g_assert_true(has_reason(other, "no_match", "another of Ann Example's works"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 0);
}

/* The adversarial check, section 12 (a live search): a release or a list
 * line that writes the title's article after it, after a comma, names the
 * same title: "Saltmere Ledger, The - Ann Example" is "The Saltmere Ledger"
 * by Ann Example, and is taken, not refused as another of her works ("its
 * title, Saltmere Ledger, The, is not The Saltmere Ledger").  A title that
 * only ends in the letters of an article is not moved. */
static void
test_article_at_the_end(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "Saltmere Ledger, The - Ann Example (2021) (epub)", NULL };
	g_autoptr(GPtrArray) found = NULL;
	g_autofree gchar *moved = axis_books_match_key("Saltmere Ledger, The");
	g_autofree gchar *front = axis_books_match_key("The Saltmere Ledger");
	g_autofree gchar *sub = axis_books_match_key("Saltmere Ledger, The: Embers");
	g_autofree gchar *sub_front = axis_books_match_key("The Saltmere Ledger: Embers");
	g_autofree gchar *word = axis_books_match_key("Saltmere Leathe");
	g_autofree gchar *word_front = axis_books_match_key("the Saltmere Lea");
	g_autofree gchar *an = axis_books_match_key("Orchard, An");
	g_autofree gchar *an_front = axis_books_match_key("An Orchard");
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *release;
	gint64 book;

	g_assert_cmpstr(moved, ==, front);
	g_assert_cmpstr(sub, ==, sub_front);
	g_assert_cmpstr(an, ==, an_front);
	g_assert_cmpstr(word, !=, word_front);
	book = saltmere(fx, names);
	report = search(fx, book, "scheduled");
	found = releases(fx, book);
	release = release_named(found, names[0]);
	g_test_message("%s: %s", names[0], release->match_text);
	g_assert_cmpint(release->match, ==, AXIS_RELEASE_MATCH_YES);
	g_assert_true(release->accepted);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 1);
}

/* The adversarial check, section 12 (a live search): the provider lists two
 * works of one title by one author, so every release of that title is
 * either, and the book could not be had at all.  No search takes one by
 * itself, "Search now" included; a manual search lists it with Grab this
 * one (the module's own rejection, not a fixed rule), whose confirmation
 * says that Axis cannot tell which of the two works it is and names the
 * other; and the grab is made.  A release ruled out as another of her works
 * stays ruled out by its fixed rule. */
static void
test_two_works_one_title(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "Ann Example - The Lanternwright (2018) (epub)",
		"Ann Example - The Lanternwright's Daughter (2019) (epub)", NULL };
	g_autoptr(GPtrArray) found = NULL;
	g_autoptr(GPtrArray) listed = NULL;
	g_autoptr(AxisAcquireHandPreview) preview = NULL;
	g_autoptr(GError) error = NULL;
	AxisAcquireHandGrabbed grabbed;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *either;
	const AxisAcquireCandidate *other;
	gint64 book;

	switch_on(fx);
	searchable(fx, names);
	book = add_with_folder(fx, lanternwright(fx));
	/* The other work: the same title, by the same author. */
	axis_test_db_exec(fx->t->db, "WITH t AS (INSERT INTO meta_title (kind, title, provider, provider_id, year,"
		" fetched_at, detail_fetched_at) VALUES ('book', 'The Lanternwright', 'openlibrary', 'OL9000078W', 2003, now(),"
		" now()) RETURNING id) INSERT INTO meta_book_credit (title_id, position, author_id, role) SELECT t.id, 0,"
		" (SELECT id FROM meta_book_author WHERE name = 'Ann Example' ORDER BY id LIMIT 1), 'author' FROM t");
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, book);
	either = release_named(found, names[0]);
	g_test_message("%s: %s", names[0], either->reasons->len > 0 ?
		((const AxisAcquireReason *)g_ptr_array_index(either->reasons, 0))->text : "");
	g_assert_false(either->accepted);
	g_assert_false(either->safety);
	g_assert_cmpint(axis_acquire_candidate_group(either), ==, AXIS_ACQUIRE_GROUP_NOT_ASKED);
	g_assert_true(has_reason(either, "two_works", "Axis cannot tell which of two works of this title by Ann Example it "
		"is: this book, or The Lanternwright by Ann Example, another work that the books provider lists"));
	other = release_named(found, names[1]);
	g_assert_true(other->safety);
	g_assert_cmpint(axis_acquire_candidate_group(other), ==, AXIS_ACQUIRE_GROUP_RULED_OUT);
	g_assert_true(has_reason(other, "no_match", "another of Ann Example's works"));
	/* A person's Search now takes none either. */
	report = search(fx, book, "manual");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 0);
	/* A manual search: Grab this one, which says what Axis cannot tell. */
	report = search(fx, book, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	{
		AxisAcquireSearchInfo *info = NULL;

		g_assert_true(axis_books_get_search(fx->books, book, TRUE, &info, &listed, NULL, &error));
		g_assert_no_error(error);
		g_assert_nonnull(info);
		axis_acquire_search_info_free(info);
	}
	either = release_named(listed, names[0]);
	g_assert_cmpint(axis_acquire_candidate_group(either), ==, AXIS_ACQUIRE_GROUP_NOT_ASKED);
	g_assert_true(axis_books_hand_preview(fx->books, book, either->id, &preview, &error));
	g_assert_no_error(error);
	g_assert_null(preview->refused);
	g_assert_nonnull(preview->caution);
	g_assert_nonnull(strstr(preview->caution, "Axis cannot tell which of two works of this title by Ann Example it "
		"is: this book, or The Lanternwright by Ann Example"));
	memset(&grabbed, 0, sizeof(grabbed));
	g_assert_true(axis_books_grab_by_hand(fx->books, book, either->id, NULL, "root", &grabbed, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 1);
}

/* Spec (books): Another author.  The title alone is not enough. */
static void
test_other_author(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { OTHER_AUTHOR, NULL };
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *other;
	gint64 book;

	book = saltmere(fx, names);
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, book);
	other = release_named(found, OTHER_AUTHOR);
	g_assert_false(other->accepted);
	g_assert_cmpint(other->match, ==, AXIS_RELEASE_MATCH_NONE);
	g_assert_true(has_reason(other, "no_match", "no author of this book is named"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 0);
}

/* Spec (books): Pacing.  Of 40 wanted books, one run queues 5, those
 * searched least recently whose time has come; the next run the next 5. */
static void
test_pacing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *queued = NULL;
	AxisBooksScheduleReport report;
	gint64 root;

	switch_on(fx);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
	/* Book n was searched n hours ago; the one searched longest ago (40) is
	 * not due yet. */
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_title (kind, title, provider, provider_id, fetched_at)"
		" SELECT 'book', 'A Made-up Book ' || n, 'openlibrary', 'OL95' || lpad(n::text, 4, '0') || 'W', now()"
		" FROM generate_series(1, 40) n");
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO book (title_id, profile_id, root_id, monitored,"
			" last_search_at, next_search_at) SELECT t.id, (SELECT id FROM book_profile WHERE built_in ORDER BY id"
			" LIMIT 1), %" G_GINT64_FORMAT ", true, now() - substr(t.title, 16)::integer * interval '1 hour',"
			" CASE WHEN t.title = 'A Made-up Book 40' THEN now() + interval '1 hour' END FROM meta_title t"
			" WHERE t.title LIKE 'A Made-up Book %%'", root);

		axis_test_db_exec(fx->t->db, sql);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 40);
	g_assert_true(axis_books_run_schedule(fx->books, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.due, ==, 39);
	g_assert_cmpuint(report.queued, ==, 5);
	queued = q(fx, "SELECT string_agg(substr(t.title, 16), ',' ORDER BY j.id) FROM job j JOIN book b"
		" ON j.dedupe_key = 'books.search:' || b.id::text JOIN meta_title t ON t.id = b.title_id"
		" WHERE j.kind = 'books.search' AND j.state = 'queued'");
	g_assert_cmpstr(queued, ==, "39,38,37,36,35");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = 'books.search' AND priority = 0"), ==, 5);
	/* Those in hand are not queued twice: the next run takes the next five. */
	g_assert_true(axis_books_run_schedule(fx->books, &report, &error));
	g_assert_cmpuint(report.due, ==, 34);
	g_assert_cmpuint(report.queued, ==, 5);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = 'books.search'"), ==, 10);
}

/* Spec (books): Twenty searches.  The twentieth automatic search with
 * nothing acceptable makes the book need attention, with the reason, and
 * its next search a week later; a manual search does not count; another
 * format profile starts over. */
static void
test_twenty_searches(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { PDF, NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reason = NULL;
	AxisAcquireSearchReport report;
	gint64 book;

	book = saltmere(fx, names);
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM book"), ==, 1);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_WANTED);
	axis_test_db_exec(fx->t->db, "UPDATE book SET searches_unfound = 19");
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM book"), ==, 20);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE next_search_at > now() + interval '6 days 23 hours'"),
		==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'attention'"), ==, 1);
	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_ATTENTION);
	g_assert_nonnull(strstr(reason, "Searched 20 times without an acceptable release"));
	g_assert_nonnull(strstr(reason, "once a week"));
	/* Not due before then. */
	{
		AxisBooksScheduleReport schedule;

		g_assert_true(axis_books_run_schedule(fx->books, &schedule, &error));
		g_assert_cmpuint(schedule.due, ==, 0);
	}
	/* A manual search is a person's look: it counts for nothing. */
	report = search(fx, book, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM book"), ==, 20);
	/* The twenty-first: still once, the attention said once. */
	report = search(fx, book, "scheduled");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM book"), ==, 21);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'attention'"), ==, 1);
	/* Another format profile: counted again from nothing, due at once. */
	{
		g_autoptr(AxisBookFacts) facts = NULL;
		gint64 any = query_int(fx, "SELECT id FROM book_profile WHERE name = 'Ebook, any format'");

		g_assert_true(axis_books_get(fx->books, book, &facts, &error));
		g_assert_true(axis_books_edit(fx->books, book, any, facts->root_id, TRUE, "root", &error));
		g_assert_no_error(error);
		g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM book"), ==, 0);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE attention IS NULL AND next_search_at IS NULL"),
			==, 1);
		g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_WANTED);
	}
}

/* Spec (books): Nothing acceptable.  The book stays Wanted, with its last
 * search in words, and each release is listed with why it was refused. */
static void
test_nothing_acceptable(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { PDF, PACK, OTHER_AUTHOR, NULL };
	g_autoptr(GPtrArray) found = NULL;
	g_autofree gchar *reason = NULL;
	AxisAcquireSearchReport report;
	gint64 book;
	guint i;

	book = saltmere(fx, names);
	report = search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_WANTED);
	g_assert_nonnull(strstr(reason, "Its last search:"));
	found = releases(fx, book);
	g_assert_cmpuint(found->len, ==, 3);
	for (i = 0; i < found->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(found, i);
		const AxisAcquireReason *first;

		g_assert_false(c->accepted);
		g_assert_nonnull(c->reasons);
		g_assert_cmpuint(c->reasons->len, >, 0);
		first = g_ptr_array_index(c->reasons, 0);
		g_assert_nonnull(first->text);
		g_assert_cmpuint(strlen(first->text), >, 10);
	}
	g_assert_true(has_reason(release_named(found, PDF), "book_format", NULL));
	g_assert_true(has_reason(release_named(found, PACK), "book_pack", NULL));
	g_assert_true(has_reason(release_named(found, OTHER_AUTHOR), "no_match", NULL));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 0);
	/* Search now asks again only after a moment. */
	{
		g_autoptr(GError) error = NULL;
		AxisBooksAsked asked;

		g_assert_true(axis_books_ask_search(fx->books, book, FALSE, "root", &asked, &error));
		g_assert_no_error(error);
		g_assert_cmpint(asked, ==, AXIS_BOOKS_ASKED_RECENT);
		g_assert_true(axis_books_ask_search(fx->books, book, TRUE, "root", &asked, &error));
		g_assert_cmpint(asked, ==, AXIS_BOOKS_ASKED_QUEUED);
		g_assert_true(axis_books_ask_search(fx->books, book, TRUE, "root", &asked, &error));
		g_assert_cmpint(asked, ==, AXIS_BOOKS_ASKED_IN_HAND);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE dedupe_key LIKE 'books.search:%:list'"), ==, 1);
	}
}

/* ── Importing a book (stage 1c) ────────────────────────────────── */

/* The seeds of the fuzz targets, made-up books. */
#define CORPUS "tests/fuzz/corpus/"

/* Where the book's file is filed in the Books folder of saltmere(). */
#define FILED_DIR "books/Ann Example/The Saltmere Ledger"
#define FILED_EPUB FILED_DIR "/The Saltmere Ledger - Ann Example.epub"

/* The book's open grab arrives at the client: its folder holds @bytes as
 * @file, the client says it is complete, and the follow-up opens its
 * import.  Returns the import's id. */
static gint64
arrive_bytes(
	Fixture     *fx,
	gint64       book,
	const gchar *bytes,
	gsize        length,
	const gchar *file
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *release = q(fx, "SELECT release_name FROM book_grab WHERE book_id = %" G_GINT64_FORMAT
		" AND closed_at IS NULL", book);
	g_autofree gchar *ref = q(fx, "SELECT d.client_ref FROM book_grab g JOIN download d ON d.id = g.download_id"
		" WHERE g.book_id = %" G_GINT64_FORMAT " AND g.closed_at IS NULL", book);
	g_autofree gchar *place = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *client_path = NULL;
	g_autofree gchar *id = NULL;
	AxisAcquireFollowReport follow;
	AxisDownloadPollReport poll;

	g_assert_nonnull(release);
	g_assert_nonnull(ref);
	place = g_build_filename(fx->disk, "downloads", "complete", release, NULL);
	path = g_build_filename(place, file, NULL);
	g_assert_cmpint(g_mkdir_with_parents(place, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, bytes, (gssize)length, &error));
	g_assert_no_error(error);
	if (!fx->mapped) {
		g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->client_id, "/data/downloads", fx->volume_id,
			"downloads", &error));
		g_assert_no_error(error);
		fx->mapped = TRUE;
	}
	client_path = g_strconcat("/data/downloads/complete/", release, NULL);
	axis_test_download_fake_set(fx->fake, ref, "completed", 2000000, client_path, NULL);
	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->client_id, NULL, &poll, &error));
	g_assert_no_error(error);
	g_assert_true(axis_books_run_follow(fx->books, &follow, &error));
	g_assert_no_error(error);
	id = q(fx, "SELECT i.id FROM import i JOIN book_grab g ON g.download_id = i.download_id WHERE g.book_id = %"
		G_GINT64_FORMAT " AND i.module = 'books' ORDER BY i.id DESC LIMIT 1", book);
	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

/* The same, the file being the seed @seed of fuzz target @target. */
static gint64
arrive(
	Fixture     *fx,
	gint64       book,
	const gchar *target,
	const gchar *seed,
	const gchar *file
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *from = g_build_filename(CORPUS, target, seed, NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(from, &bytes, &length, &error));
	g_assert_no_error(error);
	return arrive_bytes(fx, book, bytes, length, file);
}

/* ── An EPUB made in the test ──────────────────────────────────── */

static guint32
crc32_of(
	const guint8 *p,
	gsize         n
){
	guint32 crc = 0xffffffff;
	gsize i;
	guint k;

	for (i = 0; i < n; i++) {
		crc ^= p[i];
		for (k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
	}
	return ~crc;
}

static void
put16(
	GByteArray *out,
	guint       v
){
	guint8 b[2] = { (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff) };

	g_byte_array_append(out, b, 2);
}

static void
put32(
	GByteArray *out,
	guint32     v
){
	guint8 b[4] = { (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff), (guint8)((v >> 16) & 0xff), (guint8)(v >> 24) };

	g_byte_array_append(out, b, 4);
}

/* An EPUB (a ZIP of stored entries, "mimetype" first) of "The Saltmere
 * Ledger" by Ann Example whose package document gives @language and, when
 * not %NULL, the identifier @identifier.  Transfer full. */
static GByteArray *
epub_saying(
	const gchar *language,
	const gchar *identifier
){
	g_autofree gchar *opf = g_strdup_printf("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package "
		"xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\"><metadata "
		"xmlns:dc=\"http://purl.org/dc/elements/1.1/\">%s%s%s<dc:title>The Saltmere Ledger</dc:title>"
		"<dc:creator>Ann Example</dc:creator><dc:language>%s</dc:language></metadata><manifest/><spine/></package>\n",
		identifier != NULL ? "<dc:identifier id=\"id\">" : "", identifier != NULL ? identifier : "",
		identifier != NULL ? "</dc:identifier>" : "", language);
	const gchar *names[] = { "mimetype", "META-INF/container.xml", "OEBPS/content.opf" };
	const gchar *datas[] = { "application/epub+zip", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<container "
		"version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile "
		"full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n",
		opf };
	GByteArray *out = g_byte_array_new();
	g_autoptr(GByteArray) dir = g_byte_array_new();
	guint32 offsets[3];
	guint i;

	for (i = 0; i < 3; i++) {
		gsize n = strlen(datas[i]);
		guint32 crc = crc32_of((const guint8 *)datas[i], n);

		offsets[i] = out->len;
		put32(out, 0x04034b50);
		put16(out, 20);
		put16(out, 0);
		put16(out, 0);
		put32(out, 0);
		put32(out, crc);
		put32(out, (guint32)n);
		put32(out, (guint32)n);
		put16(out, (guint)strlen(names[i]));
		put16(out, 0);
		g_byte_array_append(out, (const guint8 *)names[i], strlen(names[i]));
		g_byte_array_append(out, (const guint8 *)datas[i], n);
		put32(dir, 0x02014b50);
		put16(dir, 20);
		put16(dir, 20);
		put16(dir, 0);
		put16(dir, 0);
		put32(dir, 0);
		put32(dir, crc);
		put32(dir, (guint32)n);
		put32(dir, (guint32)n);
		put16(dir, (guint)strlen(names[i]));
		put16(dir, 0);
		put16(dir, 0);
		put16(dir, 0);
		put16(dir, 0);
		put32(dir, 0);
		put32(dir, offsets[i]);
		g_byte_array_append(dir, (const guint8 *)names[i], strlen(names[i]));
	}
	{
		guint32 at = out->len;

		g_byte_array_append(out, dir->data, dir->len);
		put32(out, 0x06054b50);
		put16(out, 0);
		put16(out, 0);
		put16(out, 3);
		put16(out, 3);
		put32(out, dir->len);
		put32(out, at);
		put16(out, 0);
	}
	return out;
}

/* A new grab of the book, after an import of the one before ended: what
 * the earlier ones left is cleared (the book's file, its grabs, the jobs,
 * the downloads), and a search grabs the EPUB again. */
static void
grab_again(
	Fixture *fx,
	gint64   book
){
	g_autofree gchar *filed = g_build_filename(fx->disk, "books", "Ann Example", "The Saltmere Ledger",
		"The Saltmere Ledger - Ann Example.epub", NULL);

	(void)g_unlink(filed);
	axis_test_db_exec(fx->t->db, "DELETE FROM book_file");
	axis_test_db_exec(fx->t->db, "UPDATE import SET state = 'dismissed', finished_at = now()"
		" WHERE state IN ('waiting', 'running', 'blocked')");
	axis_test_db_exec(fx->t->db, "DELETE FROM book_grab");
	axis_test_db_exec(fx->t->db, "DELETE FROM job");
	g_assert_cmpstr(search(fx, book, "manual").outcome, ==, "grabbed");
	axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'removed' WHERE id NOT IN"
		" (SELECT download_id FROM book_grab WHERE closed_at IS NULL)");
}

/* One run of the import's job; its state after. */
static const gchar *
run_import(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;

	memset(&report, 0, sizeof(report));
	if (!axis_import_run(fx->import, import_id, NULL, &report, &error))
		g_error("the import run failed: %s", error != NULL ? error->message : "?");
	if (g_strcmp0(report.state, "imported") != 0) {
		g_autofree gchar *why = q(fx, "SELECT state || ' ' || coalesce(reason, '') || ': ' || coalesce(reason_text, '')"
			" || ' ' || blockers::text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);

		g_test_message("import %" G_GINT64_FORMAT ": %s", import_id, why);
	}
	return report.state;
}

/* The import's reasons for its book's file (import_file.reasons), as text. */
static gchar *
book_reasons(
	Fixture *fx,
	gint64   import_id
){
	return q(fx, "SELECT reasons::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND kind = 'book'"
		" ORDER BY position LIMIT 1", import_id);
}

/* A path under the test's disk. */
static gchar *
on_disk(
	Fixture     *fx,
	const gchar *rel
){
	return g_build_filename(fx->disk, rel, NULL);
}

/* The number of entries under @rel on the disk (0 when it is not there). */
static guint
entries(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = on_disk(fx, rel);
	g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
	guint n = 0;

	while (dir != NULL && g_dir_read_name(dir) != NULL)
		n++;
	return n;
}

/* "The Saltmere Ledger" grabbed as the EPUB release, its download about to
 * arrive. */
static gint64
saltmere_grabbed(Fixture *fx)
{
	static const gchar *const names[] = { EPUB, NULL };
	gint64 book = saltmere(fx, names);

	g_assert_cmpstr(search(fx, book, "scheduled").outcome, ==, "grabbed");
	return book;
}

/*
 * Spec (books): The right book.  The EPUB's package document says "The
 * Saltmere Ledger" by Ann Example in English: the check passes, the import
 * records what the file said for its page, and its file is filed.
 */
static void
test_import_right_book(Fixture *fx, gconstpointer data)
{
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	g_autofree gchar *reasons = NULL;
	g_autofree gchar *role = NULL;

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	reasons = book_reasons(fx, import);
	g_assert_nonnull(reasons);
	g_assert_nonnull(strstr(reasons, "\"c\": \"book_says\""));
	g_assert_nonnull(strstr(reasons, "The file says \\\"The Saltmere Ledger\\\" by Ann Example"));
	g_assert_nonnull(strstr(reasons, "9780000000026"));
	role = q(fx, "SELECT role || '|' || accepted FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND kind = 'book'", import);
	g_assert_cmpstr(role, ==, "book|true");
	/* What the file said is kept with the book's file. */
	{
		g_autofree gchar *said = q(fx, "SELECT said_title || '|' || said_authors || '|' || said_language || '|' ||"
			" said_isbn || '|' || format || '|' || coalesce(language, '-') || '|' || length(sha256) || '|' || came"
			" FROM book_file WHERE book_id = %" G_GINT64_FORMAT, book);

		g_assert_cmpstr(said, ==, "The Saltmere Ledger|Ann Example|en|9780000000026|epub|en|64|import");
	}
	/* The edition whose ISBN the file gives. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file f JOIN meta_book_edition e ON e.id = f.edition_id"
		" WHERE e.isbn13 = '9780000000026'"), ==, 1);
}

/*
 * Spec (books): Another book.  The file of a release for "The Saltmere
 * Ledger" says "Copper Lanterns" by Bo Sample: the import is blocked, its
 * reason says what the file says and what the book is, the book needs
 * attention and its facts carry the import (its page links to it), and
 * nothing is written to the library.  Import anyway files it.
 */
static void
test_import_another_book(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *blockers = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *source = NULL;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-copper-lanterns", "Copper Lanterns.epub");

	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = q(fx, "SELECT reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(text, "book_other: The file says it is \"Copper Lanterns\" by Bo Sample"));
	g_assert_nonnull(strstr(text, "and the book is \"The Saltmere Ledger\" by Ann Example: its title is not the "
		"book's and its author is not one of the book's. If you know it is the right book, import it anyway."));
	blockers = q(fx, "SELECT blockers::text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(blockers, "\"o\": true"));
	g_assert_cmpuint(entries(fx, "books"), ==, 0);
	source = g_build_filename(fx->disk, "downloads", "complete", EPUB, "Copper Lanterns.epub", NULL);
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));

	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_ATTENTION);
	g_assert_nonnull(strstr(reason, "The import of " EPUB " is blocked: The file says it is \"Copper Lanterns\""));
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_cmpint(facts->import_id, ==, import);
	g_assert_true(facts->import_of_grab);
	/* The grab stays open: the import is a person's to decide. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE closed_at IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_blocklist"), ==, 0);

	/* Import anyway: a person checked it. */
	g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_ANYWAY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	{
		g_autofree gchar *filed = on_disk(fx, FILED_EPUB);

		g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	}
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file WHERE said_title = 'Copper Lanterns'"), ==, 1);
}

/*
 * Spec (books): Locked by DRM.  A downloaded EPUB holds META-INF/rights.xml:
 * the import is blocked as locked by DRM, Import anyway is refused, the
 * release is on the book's blocklist, the grab is closed and the book is
 * searched for again; the download and its file are left where they are.
 */
static void
test_import_drm(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *blockers = NULL;
	g_autofree gchar *blocked = NULL;
	g_autofree gchar *kinds = NULL;
	g_autofree gchar *source = NULL;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "locked-rights", "The Saltmere Ledger.epub");

	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = q(fx, "SELECT reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(text, "book_locked: The file is locked by DRM"));
	blockers = q(fx, "SELECT blockers::text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_null(strstr(blockers, "\"o\": true"));
	g_assert_false(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_ANYWAY, -1, 0, "root", NULL, &error));
	g_assert_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED);
	g_clear_error(&error);

	blocked = q(fx, "SELECT release_name || '|' || reason FROM book_blocklist WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(blocked, ==, EPUB "|refused");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE close_reason = 'not_imported'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_BOOKS_SEARCH_KIND "'"
		" AND state = 'queued' AND payload->>'cause' = 'retry'"), ==, 1);
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(kinds, ==, "added,searched,grabbed,completed,import_blocked,blocklisted");
	/* Nothing written, nothing removed. */
	g_assert_cmpuint(entries(fx, "books"), ==, 0);
	source = g_build_filename(fx->disk, "downloads", "complete", EPUB, "The Saltmere Ledger.epub", NULL);
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
	/* The release is refused in the next search. */
	{
		g_autoptr(GPtrArray) found = NULL;
		AxisAcquireSearchReport again = search(fx, book, "retry");

		/* (Its one acceptable release is on the blocklist.) */
		g_assert_cmpstr(again.outcome, ==, "exhausted");
		found = releases(fx, book);
		g_assert_true(release_named(found, EPUB)->blocklisted);
		g_assert_true(has_reason(release_named(found, EPUB), "blocklisted", NULL));
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 1);
	}
	/* The next download of the book (here the same release, taken off the
	 * blocklist by a person) waits while the blocked import is open: a book
	 * has one import at a time.  Dismissed, it goes on. */
	{
		gint64 next;

		axis_test_db_exec(fx->t->db, "DELETE FROM book_blocklist");
		g_assert_cmpstr(search(fx, book, "manual").outcome, ==, "grabbed");
		next = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
		g_assert_cmpint(next, !=, import);
		g_assert_cmpstr(run_import(fx, next), ==, "waiting");
		g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_TO_IMPORT);
		g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, &error));
		g_assert_no_error(error);
		g_assert_cmpstr(run_import(fx, next), ==, "imported");
		g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
	}
}

/* Writes @text as @name in the folder of the book's release that arrived. */
static void
beside_the_book(
	Fixture     *fx,
	const gchar *name,
	const gchar *text
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_build_filename(fx->disk, "downloads", "complete", EPUB, name, NULL);
	g_autofree gchar *dir = g_path_get_dirname(path);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, text, -1, &error));
	g_assert_no_error(error);
}

/*
 * Spec (block-fake-releases): A fake release.  The download of the EPUB
 * release holds the right book's EPUB, and a program behind a book's
 * extension (a double extension) beside it: nothing is imported and nobody
 * is asked, the import ends "Fake release".  The release is on the book's
 * blocklist, the grab closed, the client asked to remove it with its files,
 * and the book searched for again, as after a failed download; the history
 * says so, once.  The next search refuses the release.
 */
static void
test_import_fake_release(Fixture *fx, gconstpointer data)
{
	const gchar *program = data;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = g_strdup_printf("dismissed/fake_release: Fake release: the download held a program (%s).",
		program);
	g_autofree gchar *listed = g_strdup_printf(EPUB "|fake|Fake release: the download held a program: %s. Axis imported "
		"nothing from it.", program);
	g_autofree gchar *text = NULL;
	g_autofree gchar *blocked = NULL;
	g_autofree gchar *kinds = NULL;
	g_autofree gchar *ref = NULL;
	AxisAcquireFollowReport follow;
	gint64 book = saltmere_grabbed(fx);
	gint64 import;

	ref = q(fx, "SELECT d.client_ref FROM book_grab g JOIN download d ON d.id = g.download_id WHERE g.closed_at IS NULL");
	import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	beside_the_book(fx, program, "a made-up program\n");
	beside_the_book(fx, "cover.jpg", "a made-up picture\n");

	g_assert_cmpstr(run_import(fx, import), ==, "dismissed");
	text = q(fx, "SELECT state || '/' || reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(text, said));
	{
		g_autofree gchar *taken = q(fx, "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT
			" AND role IS NOT NULL", import);

		g_assert_cmpstr(taken, ==, "0");
	}
	g_assert_cmpuint(entries(fx, "books"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);

	memset(&follow, 0, sizeof(follow));
	g_assert_true(axis_books_run_follow(fx->books, &follow, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(follow.failed, ==, 1);
	blocked = q(fx, "SELECT release_name || '|' || reason || '|' || reason_text FROM book_blocklist WHERE book_id = %"
		G_GINT64_FORMAT, book);
	g_assert_cmpstr(blocked, ==, listed);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE close_reason = 'fake'"), ==, 1);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", ref), ==, 1);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", ref), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_BOOKS_SEARCH_KIND "'"
		" AND state = 'queued' AND payload->>'cause' = 'retry'"), ==, 1);
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(kinds, ==, "added,searched,grabbed,completed,blocklisted");
	g_assert_cmpint(state_of(fx, book, NULL), !=, AXIS_BOOK_ATTENTION);
	/* Once. */
	memset(&follow, 0, sizeof(follow));
	g_assert_true(axis_books_run_follow(fx->books, &follow, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(follow.failed, ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "dismissed");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", ref), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_blocklist"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'blocklisted'"), ==, 1);
	/* The release is refused in the next search. */
	{
		g_autoptr(GPtrArray) found = NULL;
		AxisAcquireSearchReport again = search(fx, book, "retry");

		g_assert_cmpstr(again.outcome, ==, "exhausted");
		found = releases(fx, book);
		g_assert_true(release_named(found, EPUB)->blocklisted);
		g_assert_true(has_reason(release_named(found, EPUB), "blocklisted",
			"its download held a program, so it is a fake release"));
	}
}

/*
 * Spec (block-fake-releases): A small program whose name has nothing of the
 * release, beside the right book's EPUB (the dummy "RARBG_DO_NOT_MIRROR.exe"
 * of a few hundred kilobytes, and a name that merely ends in a web address),
 * is left alone: the EPUB is imported, the program is not, the import's page
 * says so, and nothing is blocked.
 */
static void
test_import_program_marker(Fixture *fx, gconstpointer data)
{
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	g_autofree gchar *words = NULL;

	beside_the_book(fx, "RARBG_DO_NOT_MIRROR.exe", "a made-up dummy program\n");
	beside_the_book(fx, "www.example.com", "a made-up web address\n");
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	{
		g_autofree gchar *filed = on_disk(fx, FILED_EPUB);

		g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	}
	words = q(fx, "SELECT string_agg(r->>'t', '|' ORDER BY f.path) FROM import_file f, jsonb_array_elements(f.reasons) r"
		" WHERE f.import_id = %" G_GINT64_FORMAT " AND r->>'c' = 'program' AND f.role IS NULL AND NOT f.accepted",
		import);
	g_assert_nonnull(strstr(words, "RARBG_DO_NOT_MIRROR.exe: a program, not imported"));
	g_assert_nonnull(strstr(words, "www.example.com: a program, not imported"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_blocklist"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE close_reason = 'imported'"), ==, 1);
}

/*
 * Spec (block-fake-releases): A book release's own files are not a fake.
 * The download holds the EPUB and the book in the other formats releases
 * carry (Kobo, Kindle, MOBI, PDF, a comic's CBZ and CBR), a cover, the
 * package document, an .nfo, a text, an .sfv and a link to a site: the EPUB
 * is imported, nothing is blocked.
 */
static void
test_import_fake_release_not_caught(Fixture *fx, gconstpointer data)
{
	static const gchar *const others[] = {
		"The Saltmere Ledger.kepub.epub", "The Saltmere Ledger.azw3", "The Saltmere Ledger.azw",
		"The Saltmere Ledger.mobi", "The Saltmere Ledger.pdf", "The Saltmere Ledger.cbz", "The Saltmere Ledger.cbr",
		"cover.jpg", "metadata.opf", "Ann Example - The Saltmere Ledger.nfo", "Read Me.txt", "release.sfv",
		"Visit Us.url", "extras/map.png"
	};
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	guint i;

	for (i = 0; i < G_N_ELEMENTS(others); i++)
		beside_the_book(fx, others[i], "made-up contents\n");
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	{
		g_autofree gchar *filed = on_disk(fx, FILED_EPUB);

		g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	}
	{
		g_autofree gchar *programs = q(fx, "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT
			" AND reasons @> '[{\"c\": \"program\"}]'", import);

		g_assert_cmpstr(programs, ==, "0");
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_blocklist"), ==, 0);
}

/*
 * Spec (books): A hostile file.  A downloaded EPUB whose entry would
 * inflate past its bound, and one whose package document declares an
 * entity: each import is blocked as a file Axis cannot read, cannot be
 * imported anyway, and nothing is written to the library.  (Every seed of
 * the readers: /book-file/hostile in test-book-file.)
 */
static void
test_import_hostile(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "unreadable-bomb", "The Saltmere Ledger.epub");

	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = q(fx, "SELECT reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(text, "book_unreadable: Axis cannot read the file within its bounds"));
	g_assert_false(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_ANYWAY, -1, 0, "root", NULL, &error));
	g_clear_error(&error);
	g_assert_cmpuint(entries(fx, "books"), ==, 0);
	/* Not DRM: no blocklist, the grab stays for a person. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_blocklist"), ==, 0);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_ATTENTION);

	/* The entity: dismissed first (one import of a book at a time), then a
	 * download of another release. */
	g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->t->db, "DELETE FROM book_grab");
	axis_test_db_exec(fx->t->db, "DELETE FROM job");
	g_assert_cmpstr(search(fx, book, "manual").outcome, ==, "grabbed");
	axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'removed' WHERE id NOT IN"
		" (SELECT download_id FROM book_grab WHERE closed_at IS NULL)");
	{
		g_autofree gchar *again = NULL;
		gint64 second;

		/* (The same release again: its folder is written anew.) */
		second = arrive(fx, book, "fuzz-book-epub", "unreadable-entity", "The Saltmere Ledger.epub");
		g_assert_cmpint(second, !=, import);
		g_assert_cmpstr(run_import(fx, second), ==, "blocked");
		again = q(fx, "SELECT reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, second);
		g_assert_nonnull(strstr(again, "book_unreadable: Axis cannot read the file within its bounds"));
		g_assert_nonnull(strstr(again, "entit"));
	}
	g_assert_cmpuint(entries(fx, "books"), ==, 0);
}

/*
 * Spec (books): Filed.  The EPUB of "The Saltmere Ledger: A Novel" by Ann
 * Example is at books/Ann Example/The Saltmere Ledger/The Saltmere Ledger
 * - Ann Example.epub, the book is In library, its grab is closed as
 * imported, the history says so, and the scheduler leaves it alone.
 */
static void
test_import_filed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *kinds = NULL;
	g_autofree gchar *kind = NULL;
	g_autofree gchar *original = NULL;
	g_autofree gchar *placed = NULL;
	gsize original_length = 0;
	gsize placed_length = 0;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	filed = on_disk(fx, FILED_EPUB);
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	/* Taken as a film's file is, by import.take_files (its default, move: a
	 * rename on the same disk), and the Usenet job removed from its client
	 * after; the job's leftover folder is judged by the films' rules (the
	 * fake client keeps no category folder, so it is left). */
	{
		g_autofree gchar *how = q(fx, "SELECT coalesce(mode, '-') || '|' || coalesce(client_removal, '-') || '|' ||"
			" coalesce(folder_removal, '-') FROM import WHERE id = %" G_GINT64_FORMAT, import);
		g_autofree gchar *source = g_build_filename(fx->disk, "downloads", "complete", EPUB, "The Saltmere Ledger.epub",
			NULL);

		g_assert_cmpstr(how, ==, "move|done|left");
		g_assert_false(g_file_test(source, G_FILE_TEST_EXISTS));
		g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 1);
	}
	g_assert_true(g_file_get_contents(CORPUS "fuzz-book-epub/ok-saltmere", &original, &original_length, &error));
	g_assert_true(g_file_get_contents(filed, &placed, &placed_length, &error));
	g_assert_cmpuint(placed_length, ==, original_length);
	g_assert_cmpint(memcmp(original, placed, original_length), ==, 0);
	/* One file, in its folder; nothing else in the Books folder. */
	g_assert_cmpuint(entries(fx, "books"), ==, 1);
	g_assert_cmpuint(entries(fx, FILED_DIR), ==, 1);
	kind = q(fx, "SELECT lf.kind || '|' || lf.rel_path FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE f.book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(kind, ==, "book|Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub");

	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_IN_LIBRARY);
	g_assert_nonnull(strstr(reason, "The Saltmere Ledger - Ann Example.epub"));
	g_assert_nonnull(strstr(reason, "Axis does not search for it again."));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE close_reason = 'imported'"), ==, 1);
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(kinds, ==, "added,searched,grabbed,completed,imported");
	{
		AxisBooksScheduleReport schedule;

		axis_test_db_exec(fx->t->db, "UPDATE book SET next_search_at = NULL");
		g_assert_true(axis_books_run_schedule(fx->books, &schedule, &error));
		g_assert_cmpuint(schedule.queued, ==, 0);
	}
	/* A search that comes anyway (a job queued before) does nothing. */
	{
		AxisAcquireSearchReport again = search(fx, book, "scheduled");

		g_assert_nonnull(again.skipped);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 1);
	}
}

/* A book's file from a Usenet job's folder: a file beside it that the import did
 * not take, which would keep an album's folder, goes with the book's: a large
 * file, the book hardlinked, or (@data: how files are taken) a small archive, or
 * (@data "bare") a file without an extension, the book hardlinked. */
static void
test_import_folder_large_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = on_disk(fx, "downloads/complete/" EPUB);
	gboolean bare = g_strcmp0(data, "bare") == 0;
	g_autofree gchar *beside = g_build_filename(folder, bare ? "b1946ac92492d2347c6235b4d2611184" : data != NULL ?
		"Bonus disc.part01.rar" : "Bonus disc.iso", NULL);
	g_autofree gchar *filed = on_disk(fx, FILED_EPUB);
	g_autofree gchar *how = NULL;
	const gchar *take = data != NULL && !bare ? data : AXIS_IMPORT_TAKE_HARDLINK;
	g_autofree gchar *done = g_strconcat(take, "|done|done", NULL);
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	gint fd;

	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_TAKE, take, &error));
	g_assert_no_error(error);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads/complete");
	fd = g_open(beside, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(ftruncate(fd, bare ? 1024 * 1024 : data != NULL ? 100 : (off_t)600 * 1024 * 1024), ==, 0);
	g_assert_cmpint(close(fd), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	how = q(fx, "SELECT mode || '|' || client_removal || '|' || folder_removal FROM import WHERE id = %" G_GINT64_FORMAT,
		import);
	g_assert_cmpstr(how, ==, done);
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
}

/*
 * Spec (books): A name that is taken.  A file of another name already
 * holds the book's path: the import does not replace it, is blocked with
 * the path, and nothing is written (not even the book's folders' other
 * files); the file that was there is as it was.
 */
static void
test_import_name_taken(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *there = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *source = NULL;
	gint64 book = saltmere_grabbed(fx);
	gint64 import;

	dir = on_disk(fx, FILED_DIR);
	there = on_disk(fx, FILED_EPUB);
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(there, "a person's own file", -1, &error));
	import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");

	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = q(fx, "SELECT reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(text, "name_taken: "));
	g_assert_nonnull(strstr(text, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub"));
	g_assert_nonnull(strstr(text, "Axis does not replace it, and nothing was written."));
	g_assert_true(g_file_get_contents(there, &after, NULL, &error));
	g_assert_cmpstr(after, ==, "a person's own file");
	g_assert_cmpuint(entries(fx, FILED_DIR), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);
	source = g_build_filename(fx->disk, "downloads", "complete", EPUB, "The Saltmere Ledger.epub", NULL);
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_ATTENTION);

	/* The person moves the file away and retries: filed. */
	g_assert_cmpint(g_unlink(there), ==, 0);
	g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(g_file_test(there, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
}

/*
 * Spec (books): A MOBI file.  A book whose file is a MOBI, its profile
 * putting EPUB first, is In library, and the scheduler does not search for
 * it: Axis does not look for a better file.
 */
static void
test_mobi_not_searched(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { MOBI, NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *format = NULL;
	g_autofree gchar *profile = NULL;
	AxisBooksScheduleReport schedule;
	gint64 book = saltmere(fx, names);
	gint64 import;

	g_assert_cmpstr(search(fx, book, "scheduled").outcome, ==, "grabbed");
	import = arrive(fx, book, "fuzz-book-mobi", "ok-saltmere", "The Saltmere Ledger.mobi");
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	filed = on_disk(fx, FILED_DIR "/The Saltmere Ledger - Ann Example.mobi");
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	format = q(fx, "SELECT format FROM book_file WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(format, ==, "mobi");
	/* /books/convert/after-import (13.42): its EPUB copy queued at once,
	 * at priority 5, in the import's transaction; the file's SHA-256
	 * recorded. */
	{
		g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM book_conversion c JOIN book_file f ON"
			" f.id = c.book_file_id JOIN job j ON j.id = c.job_id WHERE f.book_id = %" G_GINT64_FORMAT
			" AND c.state = 'queued' AND j.dedupe_key = 'books.convert:' || c.id AND j.priority = 5"
			" AND f.sha256 IS NOT NULL", book);

		g_assert_cmpint(query_int(fx, sql), ==, 1);
	}
	profile = q(fx, "SELECT p.name FROM book_profile p JOIN book b ON b.profile_id = p.id");
	g_assert_cmpstr(profile, ==, "Ebook, EPUB first");

	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
	axis_test_db_exec(fx->t->db, "UPDATE book SET next_search_at = NULL, last_search_at = NULL");
	g_assert_true(axis_books_run_schedule(fx->books, &schedule, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(schedule.queued, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_BOOKS_SEARCH_KIND "'"
		" AND state = 'queued'"), ==, 0);
}

/* A download whose one file is named .prc: a Mobipocket book inside is the
 * book's file, filed as .mobi, and its EPUB copy is queued; anything else is
 * no book's file. */
static void
test_import_prc(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { MOBI, NULL };
	g_autofree gchar *filed = on_disk(fx, FILED_DIR "/The Saltmere Ledger - Ann Example.mobi");
	g_autofree gchar *format = NULL;
	g_autofree gchar *text = NULL;
	gint64 book = saltmere(fx, names);
	gint64 import;

	g_assert_cmpstr(search(fx, book, "scheduled").outcome, ==, "grabbed");
	if (data != NULL) {
		import = arrive(fx, book, "fuzz-book-mobi", "ok-saltmere", "The Saltmere Ledger.PRC");
		g_assert_cmpstr(run_import(fx, import), ==, "imported");
		g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
		format = q(fx, "SELECT format FROM book_file WHERE book_id = %" G_GINT64_FORMAT, book);
		g_assert_cmpstr(format, ==, "mobi");
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion"), ==, 1);
		return;
	}
	import = arrive(fx, book, "fuzz-book-mobi", "notformat-palmdoc", "The Saltmere Ledger.prc");
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = q(fx, "SELECT state || ' ' || reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(text, "blocked no_book: The download holds no book file (EPUB, KEPUB, AZW3, AZW, MOBI or PDF)"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);
	g_assert_false(g_file_test(filed, G_FILE_TEST_EXISTS));
}

/* /books/convert/after-import (13.42), its other half: the conversion's
 * insert made to fail, the import commits all the same, with no
 * conversion; books.convert-check makes it later, once. */
static void
test_convert_after_import(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { MOBI, NULL };
	g_autoptr(GError) error = NULL;
	AxisBooksConvertCheckReport report;
	gint64 book = saltmere(fx, names);
	gint64 import;

	g_assert_cmpstr(search(fx, book, "scheduled").outcome, ==, "grabbed");
	import = arrive(fx, book, "fuzz-book-mobi", "ok-saltmere", "The Saltmere Ledger.mobi");
	axis_test_db_exec(fx->t->db, "ALTER TABLE book_conversion ADD CONSTRAINT test_refused CHECK (false) NOT VALID");
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "*no conversion queued for book file*");
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file WHERE format = 'mobi'"), ==, 1);
	axis_test_db_exec(fx->t->db, "ALTER TABLE book_conversion DROP CONSTRAINT test_refused");
	g_assert_true(axis_books_convert_check(fx->books, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.made, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'queued'"), ==, 1);
	/* Made: not a second, from the writer or the check. */
	g_assert_true(axis_books_convert_check(fx->books, &report, &error));
	g_assert_cmpuint(report.made, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion"), ==, 1);
}

/* /book-convert/helper/locked (13.21, the import's part): a MOBI whose KF8
 * part alone is locked (EXTH 121 in two records) is blocked at import as
 * locked by DRM, and makes no conversion. */
static void
test_convert_locked_import(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { MOBI, NULL };
	g_autofree gchar *text = NULL;
	gint64 book = saltmere(fx, names);
	gint64 import;

	g_assert_cmpstr(search(fx, book, "scheduled").outcome, ==, "grabbed");
	import = arrive(fx, book, "fuzz-book-convert", "locked-hybrid-exth-two-records", "The Saltmere Ledger.mobi");
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = q(fx, "SELECT reason FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_cmpstr(text, ==, "book_locked");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_BOOKS_CONVERT_KIND "'"), ==, 0);
}

/* ── What a review of stage 1c found ────────────────────────────── */

/* The import's state, its reason and its text, as one line. */
static gchar *
import_said(
	Fixture *fx,
	gint64   import_id
){
	return q(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, import_id);
}

/*
 * An EPUB of the right book whose ISBN is "978000000X002" (an X inside
 * thirteen characters, whose sum would pass an ISBN-13's check): it was
 * kept as an ISBN-13, and the table refused it after the file was placed,
 * at every run.  Now the ISBN is no ISBN, and the book is filed with none.
 */
static void
test_import_isbn_x(Fixture *fx, gconstpointer data)
{
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-isbn-x", "The Saltmere Ledger.epub");
	g_autofree gchar *said = NULL;

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	said = q(fx, "SELECT said_title || '|' || coalesce(said_isbn, '-') || '|' || coalesce(edition_id::text, '-')"
		" FROM book_file WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(said, ==, "The Saltmere Ledger|-|-");
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
}

/*
 * Linking a placed file fails (the table refuses it: a trigger of the test
 * stands for any cause).  The import does not stay running: it is blocked
 * for a person at once, its reason names the book and where its file is,
 * nothing is deleted, and another run leaves it so.  Once the cause is put
 * right, a retry links the file where it is.
 */
static void
test_import_link_fails(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *again = NULL;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");

	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_refuse_book_file() RETURNS trigger LANGUAGE plpgsql AS"
		" $$ BEGIN RAISE EXCEPTION 'the test refuses every book file'; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_refuse_book_file BEFORE INSERT OR UPDATE ON book_file"
		" FOR EACH ROW EXECUTE FUNCTION test_refuse_book_file()");

	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = import_said(fx, import);
	g_assert_nonnull(strstr(text, "blocked link_failed: The file of The Saltmere Ledger by Ann Example is in the "
		"library folder "));
	g_assert_nonnull(strstr(text, " at Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub, and "
		"Axis could not record it as the book's file: "));
	g_assert_nonnull(strstr(text, "the test refuses every book file"));
	g_assert_nonnull(strstr(text, "Nothing was deleted, and the file stays where it is."));
	filed = on_disk(fx, FILED_EPUB);
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_ATTENTION);
	/* Its job, run again, finds it blocked: no loop. */
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));

	/* Put right, and retried: the file is linked where it is. */
	axis_test_db_exec(fx->t->db, "DROP TRIGGER test_refuse_book_file ON book_file");
	g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	again = q(fx, "SELECT said_title || '|' || length(sha256) FROM book_file WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(again, ==, "The Saltmere Ledger|64");
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
}

/* A hook of the import that, at @at, links a file of the library to the
 * book as another way of filing would. */
typedef struct
{
	Fixture     *fx;
	gint64       book;
	const gchar *at;
	gboolean     done;
} Elsewhere;

static AxisImportHookVerdict
filed_elsewhere(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	Elsewhere *e = data;
	g_autofree gchar *file = NULL;

	if (e->done || g_strcmp0(step, e->at) != 0)
		return AXIS_IMPORT_HOOK_GO;
	e->done = TRUE;
	file = q(e->fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation) SELECT b.root_id, r.volume_id, 'Ann Example/Elsewhere.mobi',"
		" 'book', 1000, 1, 0, 1, 0, 7001, 1, false, false, false, 1, 1, 1 FROM book b JOIN library_root r"
		" ON r.id = b.root_id WHERE b.id = %" G_GINT64_FORMAT " RETURNING id", e->book);
	g_assert_nonnull(file);
	g_free(q(e->fx, "INSERT INTO book_file (book_id, file_id, format, size_bytes, came) VALUES (%" G_GINT64_FORMAT
		", %s, 'mobi', 1000, 'hand') RETURNING id", e->book, file));
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * Whether the book has a file is judged under the book's hold, before
 * anything is placed: a file linked to the book after the run first read
 * the book (another import, a person) blocks it as a book that has a file,
 * and nothing is written.  And the link refuses a second file as a last
 * line: one linked while the file was placed blocks the import, the placed
 * file left where it is and not linked.  A book has one file.
 */
static void
test_import_one_file(Fixture *fx, gconstpointer data)
{
	Elsewhere e;
	g_autofree gchar *text = NULL;
	g_autofree gchar *filed = NULL;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");

	memset(&e, 0, sizeof(e));
	e.fx = fx;
	e.book = book;
	e.at = "running";
	axis_import_set_hook(fx->import, filed_elsewhere, &e);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	g_assert_true(e.done);
	text = import_said(fx, import);
	g_assert_nonnull(strstr(text, "blocked has_file: The book has a file in the library already (Ann "
		"Example/Elsewhere.mobi)"));
	g_assert_cmpuint(entries(fx, "books"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 1);

	/* The last line: linked while the file was placed. */
	axis_import_set_hook(fx->import, NULL, NULL);
	grab_again(fx, book);
	import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	axis_test_db_exec(fx->t->db, "DELETE FROM library_file WHERE rel_path = 'Ann Example/Elsewhere.mobi'");
	memset(&e, 0, sizeof(e));
	e.fx = fx;
	e.book = book;
	e.at = "published";
	axis_import_set_hook(fx->import, filed_elsewhere, &e);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_true(e.done);
	g_free(text);
	text = import_said(fx, import);
	g_assert_nonnull(strstr(text, "blocked link_failed: The file of The Saltmere Ledger by Ann Example is in the "
		"library folder "));
	g_assert_nonnull(strstr(text, "The Saltmere Ledger by Ann Example has a file in the library already ("));
	g_assert_nonnull(strstr(text, "Ann Example/Elsewhere.mobi), and Axis gives a book one file"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.rel_path = 'Ann Example/Elsewhere.mobi'"), ==, 1);
	filed = on_disk(fx, FILED_EPUB);
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
}

/* One import of an EPUB of the book that gives @language and @identifier;
 * its state after. */
static const gchar *
import_saying(
	Fixture     *fx,
	gint64       book,
	const gchar *language,
	const gchar *identifier,
	gint64      *import_out
){
	g_autoptr(GByteArray) epub = epub_saying(language, identifier);
	gint64 import;

	grab_again(fx, book);
	import = arrive_bytes(fx, book, (const gchar *)epub->data, epub->len, "The Saltmere Ledger.epub");
	if (import_out != NULL)
		*import_out = import;
	return run_import(fx, import);
}

/*
 * The language a file gives, under a profile that takes English only: one
 * Axis does not know ("und", an empty or odd tag) is not stated, a name it
 * knows ("English") is its code, and an ISBN of an edition of the work
 * outweighs a language the profile does not take.  A language the profile
 * does not take still blocks a file that gives nothing that outweighs it.
 */
static void
test_import_language(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *language;
		const gchar *identifier;
		const gchar *state;
		const gchar *code;	/* the language kept, "-" none */
	} cases[] = {
		{ "und", NULL, "imported", "-" },
		{ "English", NULL, "imported", "en" },
		{ "en-GB", NULL, "imported", "en" },
		{ "eng", NULL, "imported", "en" },
		{ "English (US)", NULL, "imported", "-" },
		{ " ", NULL, "imported", "-" },
		{ "zz", NULL, "imported", "-" },
		{ "fr", "urn:isbn:9780000000026", "imported", "fr" },
		{ "fr", NULL, "blocked", NULL },
		{ "Deutsch", NULL, "blocked", NULL }
	};
	gint64 book = saltmere_grabbed(fx);
	guint i;

	axis_test_db_exec(fx->t->db, "UPDATE book_profile SET languages = '{en}'");
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		gint64 import = 0;
		const gchar *state = import_saying(fx, book, cases[i].language, cases[i].identifier, &import);

		if (g_strcmp0(state, cases[i].state) != 0)
			g_error("language \"%s\": %s, not %s", cases[i].language, state, cases[i].state);
		if (cases[i].code != NULL) {
			g_autofree gchar *code = q(fx, "SELECT coalesce(language, '-') FROM book_file WHERE book_id = %"
				G_GINT64_FORMAT, book);

			g_assert_cmpstr(code, ==, cases[i].code);
		} else {
			g_autofree gchar *text = import_said(fx, import);

			g_assert_nonnull(strstr(text, "blocked book_other: "));
			g_assert_nonnull(strstr(text, "is not one its format profile takes (en)"));
		}
	}
}

/* Spec (books, add-region-rule): a format profile with no languages takes
 * the installation's wanted languages at the import's check, and any
 * language when none is wanted. */
static void
test_import_language_follows(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = 0;
	const gchar *state;

	/* The built-in profiles name none: English, as the installation wants. */
	state = import_saying(fx, book, "fr", NULL, &import);
	g_assert_cmpstr(state, ==, "blocked");
	{
		g_autofree gchar *text = import_said(fx, import);

		g_assert_nonnull(strstr(text, "is not one its format profile takes (en)"));
	}
	/* None wanted: any language, as before. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_REGION_SETTING_LANGUAGES, "", &error));
	g_assert_no_error(error);
	state = import_saying(fx, book, "fr", NULL, &import);
	g_assert_cmpstr(state, ==, "imported");
}

/* A hook: the run dies right after its file was linked. */
static AxisImportHookVerdict
crash_at_linked(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	return g_strcmp0(step, "linked") == 0 ? AXIS_IMPORT_HOOK_CRASH : AXIS_IMPORT_HOOK_GO;
}

/*
 * A run that dies after its file was linked, taken up again when the file
 * can no longer be read (here its bytes are not an EPUB now): the link is
 * written again, and keeps the SHA-256 and what the file said from the
 * first read, not none.
 */
static void
test_import_relink_keeps(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *filed = NULL;
	AxisImportReport report;
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	gint fd;

	axis_import_set_hook(fx->import, crash_at_linked, NULL);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_import_run(fx->import, import, NULL, &report, &error));
	g_clear_error(&error);
	axis_import_set_hook(fx->import, NULL, NULL);
	first = q(fx, "SELECT sha256 || '|' || said_title || '|' || said_isbn FROM book_file WHERE book_id = %"
		G_GINT64_FORMAT, book);
	g_assert_nonnull(first);
	g_assert_cmpuint(strlen(first), ==, 64 + strlen("|The Saltmere Ledger|9780000000026"));

	/* Its bytes are not an EPUB now (the same file, written over). */
	filed = on_disk(fx, FILED_EPUB);
	fd = g_open(filed, O_WRONLY | O_TRUNC, 0);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(write(fd, "not a book", 10), ==, 10);
	g_assert_cmpint(close(fd), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	after = q(fx, "SELECT sha256 || '|' || said_title || '|' || said_isbn FROM book_file WHERE book_id = %"
		G_GINT64_FORMAT, book);
	g_assert_cmpstr(after, ==, first);
}

/*
 * A book's file that could be neither given its name nor put back (an import of
 * a book moves one file) stays recorded, also by a next run that finds it so: it
 * may be the only copy.  Once there is room, the book is in the library.
 */
static void
test_import_stranded(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = g_build_filename(fx->disk, "downloads", "complete", EPUB, NULL);
	g_autofree gchar *books = on_disk(fx, "books");
	g_autofree gchar *filed = on_disk(fx, FILED_EPUB);
	AxisTestStrand strand = { fx->t->db, folder, books, 0, 1, 0 };
	gint64 book = saltmere_grabbed(fx);
	gint64 import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*a moved file could not be put back in the download*");
	axis_import_set_hook(fx->import, axis_test_strand_hook, &strand);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	axis_import_set_hook(fx->import, NULL, NULL);
	axis_test_strand_assert(&strand);
	g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	axis_test_strand_assert(&strand);
	axis_test_strand_make_room(&strand);
	g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 1);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_IN_LIBRARY);
}

/* ── Handing a book over (stage 2) ──────────────────────────────── */

/* The ingest folder of these tests, on the disk's top, and the name the
 * book's file gets there. */
#define INGEST "ingest"
#define HANDED_NAME "The Saltmere Ledger - Ann Example.epub"
#define HANDED INGEST "/" HANDED_NAME
#define HANDED_TITLE "The Saltmere Ledger by Ann Example"
#define DOWNLOADED "downloads/complete/" EPUB "/The Saltmere Ledger.epub"

/* "The Saltmere Ledger" in an ingest folder ("Reader inbox", the folder
 * INGEST of @disk, volume @volume), grabbed as the EPUB release.  *@root:
 * the folder's id. */
static gint64
saltmere_ingest(
	Fixture     *fx,
	gint64       volume,
	const gchar *disk,
	gint64      *root
){
	static const gchar *const names[] = { EPUB, NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_build_filename(disk, INGEST, NULL);
	AxisBooksAdd spec;
	gint64 book = 0;

	switch_on(fx);
	searchable(fx, names);
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, volume, INGEST, AXIS_MEDIA_BOOKS, "Reader inbox",
		AXIS_ROOT_MODE_HANDOVER, root, &error));
	g_assert_no_error(error);
	memset(&spec, 0, sizeof(spec));
	spec.title_id = find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK);
	spec.root_id = *root;
	spec.monitored = TRUE;
	g_assert_true(axis_books_add(fx->books, &spec, "root", &book, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(search(fx, book, "scheduled").outcome, ==, "grabbed");
	return book;
}

/* The same, on the test's disk, the EPUB arrived.  *@import: its import. */
static gint64
handed_saltmere(
	Fixture *fx,
	gint64  *root,
	gint64  *import
){
	gint64 book = saltmere_ingest(fx, fx->volume_id, fx->disk, root);

	*import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	return book;
}

/* /books/handover/original-not-converted (13.53): a MOBI handed to an
 * ingest folder is handed over as it arrived, and Axis makes no EPUB copy
 * of it, at the import or from books.convert-check. */
static void
test_handover_mobi_not_converted(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { MOBI, NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_build_filename(fx->disk, INGEST, NULL);
	g_autofree gchar *handed = NULL;
	AxisBooksConvertCheckReport report;
	AxisBooksAdd spec;
	gint64 book = 0;
	gint64 root = 0;
	gint64 import;

	switch_on(fx);
	searchable(fx, names);
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, INGEST, AXIS_MEDIA_BOOKS, "Reader inbox",
		AXIS_ROOT_MODE_HANDOVER, &root, &error));
	memset(&spec, 0, sizeof(spec));
	spec.title_id = find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK);
	spec.root_id = root;
	spec.monitored = TRUE;
	g_assert_true(axis_books_add(fx->books, &spec, "root", &book, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(search(fx, book, "scheduled").outcome, ==, "grabbed");
	import = arrive(fx, book, "fuzz-book-mobi", "ok-saltmere", "The Saltmere Ledger.mobi");
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	handed = on_disk(fx, INGEST "/The Saltmere Ledger - Ann Example.mobi");
	g_assert_true(g_file_test(handed, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion"), ==, 0);
	g_assert_true(axis_books_convert_check(fx->books, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.made, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion"), ==, 0);
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);
}

/* The import's reason, as "state code: text". */
static gchar *
import_state(
	Fixture *fx,
	gint64   import
){
	return q(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, import);
}

/* The work file of @import's hand-over, relative to the disk. */
static gchar *
work_file(gint64 import)
{
	return g_strdup_printf(".axis-work/.axis-partial-%" G_GINT64_FORMAT, import);
}

/* Whether the file at @rel holds the seed's bytes. */
static gboolean
holds_the_book(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = on_disk(fx, rel);
	g_autofree gchar *original = NULL;
	g_autofree gchar *placed = NULL;
	gsize original_length = 0;
	gsize placed_length = 0;

	if (!g_file_get_contents(CORPUS "fuzz-book-epub/ok-saltmere", &original, &original_length, NULL) ||
	    !g_file_get_contents(path, &placed, &placed_length, NULL))
		return FALSE;
	return original_length == placed_length && memcmp(original, placed, original_length) == 0;
}

/* The book's next hand-over: what the earlier one left is cleared (its file
 * in the folder, its record), and the EPUB is grabbed again and arrives. */
static gint64
hand_again(
	Fixture *fx,
	gint64   book
){
	g_autofree gchar *handed = on_disk(fx, HANDED);

	(void)g_unlink(handed);
	axis_test_db_exec(fx->t->db, "DELETE FROM book_handover");
	grab_again(fx, book);
	return arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
}

/* A hook: the run dies at the step @at, once. */
typedef struct
{
	const gchar *at;
	guint        seen;
} CrashAt;

static AxisImportHookVerdict
crash_at(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	CrashAt *c = data;

	if (g_strcmp0(step, c->at) != 0 || c->seen > 0)
		return AXIS_IMPORT_HOOK_GO;
	c->seen++;
	return AXIS_IMPORT_HOOK_CRASH;
}

/* One run of the import that dies at @at, as the daemon stopped there. */
static void
crash_run(
	Fixture     *fx,
	gint64       import,
	const gchar *at
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	CrashAt c;

	c.at = at;
	c.seen = 0;
	axis_import_set_hook(fx->import, crash_at, &c);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_import_run(fx->import, import, NULL, &report, &error));
	g_assert_nonnull(error);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(c.seen, ==, 1);
}

static void
retry(
	Fixture *fx,
	gint64   import
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_import_act(fx->import, import, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
}

/* The names of what the inotify watch @fd saw, as "<event> <name>;" for
 * each event of a name in the folder (the folder's own opening and closing
 * are left out). */
static gchar *
seen_names(gint fd)
{
	GString *out = g_string_new(NULL);
	gchar buffer[8192] __attribute__((aligned(__alignof__(struct inotify_event))));
	gssize n;

	while ((n = read(fd, buffer, sizeof(buffer))) > 0) {
		gchar *p;

		for (p = buffer; p < buffer + n; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len) {
			const struct inotify_event *e = (const struct inotify_event *)p;

			if (e->len == 0)
				continue;
			if (e->mask & IN_CREATE)
				g_string_append_printf(out, "create %s;", e->name);
			if (e->mask & IN_MOVED_TO)
				g_string_append_printf(out, "moved_to %s;", e->name);
			if (e->mask & IN_MODIFY)
				g_string_append_printf(out, "modify %s;", e->name);
			if (e->mask & IN_CLOSE_WRITE)
				g_string_append_printf(out, "close_write %s;", e->name);
			if (e->mask & IN_ATTRIB)
				g_string_append_printf(out, "attrib %s;", e->name);
			if (e->mask & (IN_DELETE | IN_MOVED_FROM))
				g_string_append_printf(out, "gone %s;", e->name);
			if (e->mask & (IN_OPEN | IN_ACCESS))
				g_string_append_printf(out, "read %s;", e->name);
		}
	}
	return g_string_free(out, FALSE);
}

/*
 * Spec (books): Handed over.  A checked EPUB of "The Saltmere Ledger" whose
 * folder is an ingest folder appears there under its final name in one
 * rename (a watch on the folder sees one move into it, and no other name,
 * no write and no read), readable by others, the very bytes; the hand-over
 * is recorded with the name, the size, the inode and the SHA-256; the
 * download's file is copied, never moved; nothing else is made in the
 * folder, the work area is left empty, and the folder is not scanned.
 */
static void
test_handover_handed_over(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *handed = NULL;
	g_autofree gchar *seen = NULL;
	g_autofree gchar *record = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *kinds = NULL;
	g_autofree gchar *how = NULL;
	struct stat st;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);
	gint watch;

	folder = on_disk(fx, INGEST);
	watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	g_assert_cmpint(watch, >=, 0);
	g_assert_cmpint(inotify_add_watch(watch, folder, IN_ALL_EVENTS), >=, 0);

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	seen = seen_names(watch);
	close(watch);
	g_assert_cmpstr(seen, ==, "moved_to " HANDED_NAME ";");

	handed = on_disk(fx, HANDED);
	g_assert_cmpint(g_lstat(handed, &st), ==, 0);
	g_assert_true(S_ISREG(st.st_mode));
	g_assert_cmpint(st.st_mode & 0777, ==, 0644);
	g_assert_cmpint(st.st_nlink, ==, 1);
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	/* Copied, whatever import.take_files says (its default is move). */
	g_assert_true(holds_the_book(fx, DOWNLOADED));
	how = q(fx, "SELECT mode || '|' || coalesce(client_removal, '-') || '|' || root_id FROM import WHERE id = %"
		G_GINT64_FORMAT, import);
	expected = g_strdup_printf("copy|done|%" G_GINT64_FORMAT, root);
	g_assert_cmpstr(how, ==, expected);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 1);

	/* The record: the name, the size, the inode, the SHA-256. */
	record = q(fx, "SELECT name || '|' || size_bytes || '|' || inode || '|' || length(sha256) || '|' || format || '|' ||"
		" folder || '|' || folder_name || '|' || state || '|' || release_name || '|' || (root_id = %" G_GINT64_FORMAT ")"
		" FROM book_handover WHERE book_id = %" G_GINT64_FORMAT, root, book);
	g_free(expected);
	expected = g_strdup_printf(HANDED_NAME "|%" G_GINT64_FORMAT "|%" G_GUINT64_FORMAT "|64|epub|" INGEST "|Reader inbox|"
		"handed|" EPUB "|true", (gint64)st.st_size, (guint64)st.st_ino);
	g_assert_cmpstr(record, ==, expected);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover WHERE step = 'recorded'"), ==, 1);

	/* The book waits for the application to take it; nothing else is
	 * searched for or grabbed. */
	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_TO_IMPORT);
	g_assert_nonnull(strstr(reason, "Its file was handed to the ingest folder Reader inbox as " HANDED_NAME " on "));
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_cmpstr(kinds, ==, "added,searched,grabbed,completed,handed_over");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab WHERE close_reason = 'imported'"), ==, 1);
	{
		AxisBooksScheduleReport schedule;
		AxisAcquireSearchReport again;

		axis_test_db_exec(fx->t->db, "UPDATE book SET next_search_at = NULL");
		g_assert_true(axis_books_run_schedule(fx->books, &schedule, &error));
		g_assert_cmpuint(schedule.queued, ==, 0);
		again = search(fx, book, "scheduled");
		g_assert_nonnull(again.skipped);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_grab"), ==, 1);
	}

	/* The scanner leaves an ingest folder out. */
	g_assert_false(axis_library_request_scan(fx->t->library, root, NULL, &error));
	g_assert_error(error, AXIS_LIBRARY_ERROR, AXIS_LIBRARY_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "is an ingest folder, which Axis does not scan"));
	g_clear_error(&error);
	/* Its kind changes back once nothing is being put there. */
	g_assert_true(axis_storage_set_root_mode(fx->t->storage, root, AXIS_ROOT_MODE_KEEP, &error));
	g_assert_no_error(error);
}

/*
 * Spec (books): A crash before the rename.  A run that stops with the file
 * written to the work area leaves nothing of it in the ingest folder, and
 * the next run finishes the hand-over; one that stops in the copy (its file
 * left partly written) has that file removed and copies again.  A file at
 * the work file's name that is not the verified copy (the copy changed in
 * place, or another file there, whatever its inode) is left as it is, not
 * handed over, and blocks the import until a person removes it.
 * The kind of the folder is not changed while the hand-over is under way.
 */
static void
test_handover_crash_before_rename(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *work = NULL;
	g_autofree gchar *text = NULL;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	/* Stopped after the copy was verified, before the rename. */
	crash_run(fx, import, "handover-copied");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	work = work_file(import);
	g_assert_true(holds_the_book(fx, work));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover WHERE step = 'copied'"), ==, 1);
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, root, AXIS_ROOT_MODE_KEEP, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "1 import began to put a file into this folder and has not finished."));
	g_clear_error(&error);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'handed'"), ==, 1);

	/* Stopped in the copy, its work file partly written (made here as the
	 * copy's own file: the copy removes what it wrote when it fails). */
	import = hand_again(fx, book);
	crash_run(fx, import, "handover-copying");
	g_free(work);
	work = work_file(import);
	{
		g_autofree gchar *path = on_disk(fx, work);
		g_autofree gchar *sql = NULL;
		struct stat st;

		g_assert_true(g_file_set_contents(path, "PK\003\004 a part", -1, &error));
		g_assert_cmpint(g_lstat(path, &st), ==, 0);
		sql = g_strdup_printf("UPDATE import_handover SET work_inode = %" G_GUINT64_FORMAT " WHERE import_id = %"
			G_GINT64_FORMAT " AND step = 'copying'", (guint64)st.st_ino, import);
		axis_test_db_exec(fx->t->db, sql);
	}
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);

	/* A file at the work file's name that is not the verified copy, while the
	 * run was away: never removed, whatever its inode is (an inode number
	 * proves nothing: a file system may give a freed one to the next file
	 * made).  It is left as it is, nothing is handed over, and the import
	 * blocks with one sentence, again at a retry while the file is there.
	 * Three ways to come by it: the copy written over in place; the copy's
	 * file removed and another made (on a file system that reuses inode
	 * numbers it gets the old one); another made first and moved over the
	 * copy (it never gets the old one). */
	{
		static const gchar *const ways[] = { "in place", "removed and made", "moved over" };
		guint way;

		for (way = 0; way < G_N_ELEMENTS(ways); way++) {
			g_autofree gchar *path = NULL;
			g_autofree gchar *after = NULL;
			g_autofree gchar *sentence = NULL;
			const gchar *content = way == 0 ? "XX" : "not Axis's";

			g_test_message("the file at the work name: %s", ways[way]);
			import = hand_again(fx, book);
			crash_run(fx, import, "handover-copied");
			g_free(work);
			work = work_file(import);
			path = on_disk(fx, work);
			if (way == 0) {
				gint fd = g_open(path, O_WRONLY, 0);

				g_assert_cmpint(fd, >=, 0);
				g_assert_cmpint(write(fd, "XX", 2), ==, 2);
				g_assert_cmpint(close(fd), ==, 0);
			} else if (way == 1) {
				g_assert_cmpint(g_unlink(path), ==, 0);
				g_assert_true(g_file_set_contents(path, content, -1, &error));
			} else {
				g_autofree gchar *other = g_strconcat(path, ".other", NULL);

				g_assert_true(g_file_set_contents(other, content, -1, &error));
				g_assert_cmpint(g_rename(other, path), ==, 0);
			}
			sentence = g_strdup_printf("blocked copy_changed: Axis did not hand %s to the ingest folder Reader inbox "
				"(folder " INGEST " on disk Disk one): the file at %s in the work area of disk Disk one is not "
				"the copy Axis verified. Axis left it as it is and wrote nothing in the ingest folder. Remove or move "
				"that file, then retry the import", HANDED_TITLE, work);
			g_assert_cmpstr(run_import(fx, import), ==, "blocked");
			g_free(text);
			text = import_state(fx, import);
			g_assert_nonnull(strstr(text, sentence));
			g_assert_nonnull(strstr(text, "starts afresh from the download's file"));
			g_assert_null(strstr(text, "removed its copy"));
			g_assert_true(g_file_get_contents(path, &after, NULL, &error));
			if (way == 0)
				g_assert_cmpmem(after, 2, "XX", 2);
			else
				g_assert_cmpstr(after, ==, content);
			g_assert_cmpuint(entries(fx, INGEST), ==, 0);

			/* A retry while the file is there blocks again, the same way. */
			retry(fx, import);
			g_assert_cmpstr(run_import(fx, import), ==, "blocked");
			g_free(text);
			text = import_state(fx, import);
			g_assert_nonnull(strstr(text, sentence));
			g_assert_cmpuint(entries(fx, INGEST), ==, 0);
			g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS));

			/* Removed by the person, a retry starts afresh. */
			g_assert_cmpint(g_unlink(path), ==, 0);
			retry(fx, import);
			g_assert_cmpstr(run_import(fx, import), ==, "imported");
			g_assert_true(holds_the_book(fx, HANDED));
			g_assert_cmpuint(entries(fx, INGEST), ==, 1);
			g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
		}
	}
	g_assert_true(axis_storage_set_root_mode(fx->t->storage, root, AXIS_ROOT_MODE_KEEP, &error));
	g_assert_no_error(error);
}

/*
 * The daemon stopped between the rename and the record: the next run
 * records the hand-over once, of the file in the folder; stopped after the
 * record, it finishes without a second.  And a run that stopped with the
 * rename made but not yet written down finds the file by its inode, or
 * finds it taken by the application meanwhile.
 */
static void
test_handover_crash_after_rename(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	g_autofree gchar *handed = NULL;
	struct stat st;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);
	guint64 ino;

	crash_run(fx, import, "handover-handed");
	handed = on_disk(fx, HANDED);
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpint(g_lstat(handed, &st), ==, 0);
	ino = (guint64)st.st_ino;
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_cmpint(g_lstat(handed, &st), ==, 0);
	g_assert_cmpuint((guint64)st.st_ino, ==, ino);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT inode FROM book_handover"), ==, (gint64)ino);
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);

	/* Stopped after the record. */
	import = hand_again(fx, book);
	crash_run(fx, import, "handover-recorded");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 1);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 1);
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);

	/* Renamed, and stopped before that was written down: found by inode. */
	import = hand_again(fx, book);
	crash_run(fx, import, "handover-handed");
	axis_test_db_exec(fx->t->db, "UPDATE import_handover SET step = 'copied', dest_inode = NULL"
		" WHERE step = 'handed'");
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 1);

	/* The same, and the application took the file before the run came back:
	 * handed over, and said so. */
	import = hand_again(fx, book);
	crash_run(fx, import, "handover-handed");
	axis_test_db_exec(fx->t->db, "UPDATE import_handover SET step = 'copied', dest_inode = NULL"
		" WHERE step = 'handed'");
	g_assert_cmpint(g_unlink(handed), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	text = q(fx, "SELECT reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import);
	g_assert_nonnull(strstr(text, "the library application took it."));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 1);
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
}

/* The watch's turn now, the hand-overs due. */
static AxisBooksHandoverReport
watch_now(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisBooksHandoverReport report;

	axis_test_db_exec(fx->t->db, "UPDATE book_handover SET next_look_at = now() - interval '1 second'");
	g_assert_true(axis_books_watch_handovers(fx->books, &report, &error));
	g_assert_no_error(error);
	return report;
}

/*
 * Spec (books): Taken.  The library application takes the file within ten
 * minutes: the book is Handed over, and its history says when.  A file at
 * the name that is not the one Axis wrote (another inode, or the same file
 * grown) counts as taken and is not touched; a hand-over not yet due is not
 * looked at, and one still there in its first hour is looked at again in a
 * minute.
 */
static void
test_handover_taken(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *handed = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *after = NULL;
	AxisBooksHandoverReport report;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	handed = on_disk(fx, HANDED);

	/* Not due: not looked at.  Due and still there: looked at again in a
	 * minute, nothing changed. */
	g_assert_true(axis_books_watch_handovers(fx->books, &report, &error));
	g_assert_cmpuint(report.looked, ==, 0);
	report = watch_now(fx);
	g_assert_cmpuint(report.looked, ==, 1);
	g_assert_cmpuint(report.taken + report.not_taken + report.unknown, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'handed'"
		" AND next_look_at BETWEEN now() + interval '50 seconds' AND now() + interval '70 seconds'"), ==, 1);

	/* Taken. */
	g_assert_cmpint(g_unlink(handed), ==, 0);
	report = watch_now(fx);
	g_assert_cmpuint(report.taken, ==, 1);
	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_HANDED_OVER);
	g_assert_nonnull(strstr(reason, "and the library application took it on "));
	said = q(fx, "SELECT kind || ': ' || text FROM book_event WHERE book_id = %" G_GINT64_FORMAT
		" ORDER BY id DESC LIMIT 1", book);
	g_assert_cmpstr(said, ==, "handover_taken: The library application took the file handed to the ingest folder "
		"Reader inbox as " HANDED_NAME ": it is no longer there as Axis wrote it. That says only that the application "
		"processed it; whether it added the book, converted it or set it aside as failed is for the application to say.");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'taken' AND taken_at IS NOT NULL"),
		==, 1);
	/* Not searched for again. */
	g_assert_nonnull(search(fx, book, "scheduled").skipped);

	/* Another file at the name: taken, and not touched. */
	import = hand_again(fx, book);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_cmpint(g_unlink(handed), ==, 0);
	g_assert_true(g_file_set_contents(handed, "another program's file", -1, &error));
	report = watch_now(fx);
	g_assert_cmpuint(report.taken, ==, 1);
	g_assert_true(g_file_get_contents(handed, &after, NULL, &error));
	g_assert_cmpstr(after, ==, "another program's file");

	/* The same file grown: taken, and not touched. */
	g_assert_cmpint(g_unlink(handed), ==, 0);
	import = hand_again(fx, book);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	{
		gint fd = g_open(handed, O_WRONLY | O_APPEND, 0);

		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(write(fd, "more", 4), ==, 4);
		g_assert_cmpint(close(fd), ==, 0);
	}
	report = watch_now(fx);
	g_assert_cmpuint(report.taken, ==, 1);
	g_assert_true(g_file_test(handed, G_FILE_TEST_IS_REGULAR));
}

/*
 * Spec (books): Not taken.  The file is still in the ingest folder after an
 * hour: the book needs attention (its notice, on "Needs attention", is
 * test-web-books's), and "Take it back" moves the file into the recycle
 * folder of its disk, under the folder's guard; the book is wanted again.
 * A file that is gone when it is taken back was taken; one that changed is
 * left where it is.
 */
static void
test_handover_not_taken(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *handed = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *kinds = NULL;
	AxisBooksHandoverReport report;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	handed = on_disk(fx, HANDED);
	axis_test_db_exec(fx->t->db, "UPDATE book_handover SET handed_at = now() - interval '2 hours'");
	report = watch_now(fx);
	g_assert_cmpuint(report.not_taken, ==, 1);
	g_assert_cmpint(state_of(fx, book, &reason), ==, AXIS_BOOK_ATTENTION);
	g_assert_nonnull(strstr(reason, "and the library application has not taken it."));
	/* Looked at hourly after its first hour; still there, still not taken. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'not_taken'"
		" AND next_look_at > now() + interval '50 minutes'"), ==, 1);
	report = watch_now(fx);
	g_assert_cmpuint(report.looked, ==, 1);
	g_assert_cmpuint(report.not_taken, ==, 0);
	g_assert_true(g_file_test(handed, G_FILE_TEST_IS_REGULAR));

	/* Taken back: into the recycle folder of its disk. */
	g_assert_true(axis_books_take_back(fx->books, book, "root", &said, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(said, ==, "Taken back: the file is in the recycle folder of its disk, and the book is wanted "
		"again.");
	g_assert_false(g_file_test(handed, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	recycled = q(fx, "SELECT recycle_path || '|' || state || '|' || (remove_after > now()) FROM import_recycle");
	g_assert_nonnull(recycled);
	g_assert_true(g_str_has_suffix(recycled, "/" INGEST "/" HANDED_NAME "|kept|true"));
	g_assert_true(g_str_has_prefix(recycled, ".axis-recycle/"));
	{
		g_autofree gchar *rel = g_strndup(recycled, strchr(recycled, '|') - recycled);

		g_assert_true(holds_the_book(fx, rel));
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'taken_back' AND back_by = 'root'"
		" AND back_at IS NOT NULL"), ==, 1);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_WANTED);
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_true(g_str_has_suffix(kinds, ",handed_over,handover_not_taken,taken_back"));
	/* Nothing waits now. */
	g_assert_false(axis_books_take_back(fx->books, book, "root", NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);

	/* Gone when taken back: taken. */
	axis_test_db_exec(fx->t->db, "DELETE FROM import_recycle");
	import = hand_again(fx, book);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_cmpint(g_unlink(handed), ==, 0);
	g_free(said);
	g_assert_true(axis_books_take_back(fx->books, book, "root", &said, &error));
	g_assert_no_error(error);
	g_assert_nonnull(strstr(said, "The file was no longer in the ingest folder"));
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_HANDED_OVER);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);

	/* Changed (grown) when taken back: left where it is. */
	import = hand_again(fx, book);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	{
		gint fd = g_open(handed, O_WRONLY | O_APPEND, 0);

		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(write(fd, "more", 4), ==, 4);
		g_assert_cmpint(close(fd), ==, 0);
	}
	g_assert_false(axis_books_take_back(fx->books, book, "root", NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE);
	g_assert_nonnull(strstr(error->message, "the file was not taken back: "));
	g_clear_error(&error);
	g_assert_true(g_file_test(handed, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'handed'"), ==, 1);
}

/*
 * The ingest folder as it is: missing (Axis does not make it), not
 * writable, a link, a name taken there, or no room on its disk: the import
 * is blocked (or waits for room) saying what to put right, nothing is
 * written in the folder or left in the work area, the download's file and
 * what is in the folder are as they were; put right, a retry hands it over.
 */
static void
test_handover_folder_problems(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *handed = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *elsewhere = NULL;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	folder = on_disk(fx, INGEST);
	handed = on_disk(fx, HANDED);

	/* Missing. */
	g_assert_cmpint(g_rmdir(folder), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = import_state(fx, import);
	g_assert_nonnull(strstr(text, "blocked ingest_missing: The ingest folder Reader inbox (folder " INGEST " on disk "
		"Disk one) is not there: "));
	g_assert_nonnull(strstr(text, "Axis never makes an ingest folder itself"));
	g_assert_nonnull(strstr(text, "Nothing was written in the folder."));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_true(holds_the_book(fx, DOWNLOADED));
	g_assert_cmpint(g_mkdir(folder, 0755), ==, 0);
	retry(fx, import);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));

	/* A name taken there. */
	import = hand_again(fx, book);
	g_assert_true(g_file_set_contents(handed, "a person's own file", -1, &error));
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	g_free(text);
	text = import_state(fx, import);
	g_assert_nonnull(strstr(text, "blocked name_taken: A file named " HANDED_NAME " is in the ingest folder Reader "
		"inbox (folder " INGEST " on disk Disk one) already, and Axis does not hand a book over under a name that is "
		"taken, nor replace what is there. Nothing was written in the folder."));
	g_assert_true(g_file_get_contents(handed, &after, NULL, &error));
	g_assert_cmpstr(after, ==, "a person's own file");
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 0);
	g_assert_cmpint(g_unlink(handed), ==, 0);
	retry(fx, import);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));

	/* Not writable (root may write anywhere: not tried as root). */
	if (geteuid() != 0) {
		import = hand_again(fx, book);
		g_assert_cmpint(g_chmod(folder, 0555), ==, 0);
		g_assert_cmpstr(run_import(fx, import), ==, "blocked");
		g_assert_cmpint(g_chmod(folder, 0755), ==, 0);
		g_free(text);
		text = import_state(fx, import);
		g_assert_nonnull(strstr(text, "blocked ingest_not_writable: Axis may not write in the ingest folder Reader "
			"inbox (folder " INGEST " on disk Disk one): "));
		g_assert_cmpuint(entries(fx, INGEST), ==, 0);
		g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
		retry(fx, import);
		g_assert_cmpstr(run_import(fx, import), ==, "imported");
		g_assert_true(holds_the_book(fx, HANDED));
	}

	/* No room (less than the copy and the floor): waits, nothing written. */
	import = hand_again(fx, book);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "8000000GiB", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, import), ==, "waiting");
	g_free(text);
	text = import_state(fx, import);
	g_assert_nonnull(strstr(text, "waiting no_space: Disk one, where the ingest folder Reader inbox is, has "));
	g_assert_nonnull(strstr(text, "Nothing was written."));
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "1MiB", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));

	/* A link where the folder is: refused, nothing written where it leads. */
	import = hand_again(fx, book);
	elsewhere = on_disk(fx, "elsewhere");
	g_assert_cmpint(g_mkdir(elsewhere, 0755), ==, 0);
	g_assert_cmpint(g_rmdir(folder), ==, 0);
	g_assert_cmpint(symlink("elsewhere", folder), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	g_free(text);
	text = import_state(fx, import);
	g_assert_nonnull(strstr(text, "blocked ingest_refused: Axis does not hand a book to the ingest folder Reader inbox"));
	g_assert_cmpuint(entries(fx, "elsewhere"), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_true(holds_the_book(fx, DOWNLOADED));
}

/*
 * A second hand-over of the same book: while the first waits in the folder,
 * a new import of the book is blocked (it cannot be overridden: take the
 * file back first); once the first was taken, a new import is blocked as a
 * book the library application has, and "import anyway" hands it over
 * again.  Nothing is written while it is blocked.
 */
static void
test_handover_second(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *handed = NULL;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);
	gint64 second;

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	handed = on_disk(fx, HANDED);

	/* The first waits in the folder (a search skips the book now: the
	 * second grab is made as if it had been made before). */
	axis_test_db_exec(fx->t->db, "UPDATE book_handover SET state = 'taken_back', back_at = now()");
	grab_again(fx, book);
	axis_test_db_exec(fx->t->db, "UPDATE book_handover SET state = 'handed', back_at = NULL");
	second = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	g_assert_cmpstr(run_import(fx, second), ==, "blocked");
	text = import_state(fx, second);
	g_assert_nonnull(strstr(text, "blocked handover_open: "));
	g_assert_false(axis_import_act(fx->import, second, AXIS_IMPORT_ACT_ANYWAY, -1, 0, "root", NULL, &error));
	g_assert_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 1);

	/* The first taken: blocked as a book the application has; anyway. */
	g_assert_cmpint(g_unlink(handed), ==, 0);
	g_assert_cmpuint(watch_now(fx).taken, ==, 1);
	g_assert_cmpstr(run_import(fx, second), ==, "blocked");
	g_free(text);
	text = import_state(fx, second);
	g_assert_nonnull(strstr(text, "blocked handover_open: "));
	retry(fx, second);
	g_assert_cmpstr(run_import(fx, second), ==, "blocked");
	g_free(text);
	text = import_state(fx, second);
	g_assert_nonnull(strstr(text, "blocked handed_over: "));
	g_assert_nonnull(strstr(text, "If you want this file too, import it anyway."));
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_true(axis_import_act(fx->import, second, AXIS_IMPORT_ACT_ANYWAY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run_import(fx, second), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'handed'"), ==, 1);
}

/* ── The review of stage 2 ─────────────────────────────────────── */

/* What the query @format says, a number (-1 when nothing). */
static gint64
count_of(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gint64
count_of(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	return query_int(fx, sql);
}

/* The hand-over's record, its folder and its state, as
 * "state|root|folder|folder_name". */
static gchar *
handover_record(Fixture *fx)
{
	return q(fx, "SELECT state || '|' || coalesce(root_id::text, 'none') || '|' || folder || '|' || folder_name"
		" FROM book_handover ORDER BY id DESC LIMIT 1");
}

/* The recycle folder's file of the hand-over taken back, relative to the
 * disk ("" when there is none). */
static gchar *
taken_back_file(Fixture *fx)
{
	g_autofree gchar *path = q(fx, "SELECT coalesce(recycle_path, '') FROM import_recycle WHERE state = 'kept'"
		" ORDER BY id DESC LIMIT 1");

	return path != NULL ? g_steal_pointer(&path) : g_strdup("");
}

/* A hook: a second "Take it back" of the same book, on a thread of its own,
 * begins while the first has moved the file and not yet recorded it; the
 * first goes on once the second waits for it (or is over). */
typedef struct
{
	Fixture  *fx;
	gint64    book;
	GThread  *thread;
	gboolean  ok;
	GError   *error;
	gchar    *said;
	gint      done;
	guint     seen;
} SecondClick;

static gpointer
second_click_run(gpointer data)
{
	SecondClick *s = data;

	s->ok = axis_books_take_back(s->fx->books, s->book, "root", &s->said, &s->error);
	g_atomic_int_set(&s->done, 1);
	return NULL;
}

static AxisImportHookVerdict
second_click(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	SecondClick *s = data;
	gint64 until;

	if (g_strcmp0(step, "take_back_moved") != 0 || s->seen++ > 0)
		return AXIS_IMPORT_HOOK_GO;
	s->thread = g_thread_new("second-click", second_click_run, s);
	until = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
	while (!g_atomic_int_get(&s->done) && g_get_monotonic_time() < until &&
	       query_int(s->fx, "SELECT count(*) FROM pg_stat_activity WHERE datname = current_database()"
	           " AND wait_event_type = 'Lock'") == 0)
		g_usleep(20000);
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * "Take it back" twice at once (two clicks, or two people): the second waits
 * for the first, which moves the file and records it, and then finds nothing
 * left to take back.  The file is in the recycle folder, and the book is
 * wanted again; nothing says the application took it.
 */
static void
test_handover_take_back_twice(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *kinds = NULL;
	SecondClick s;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	memset(&s, 0, sizeof(s));
	s.fx = fx;
	s.book = book;
	axis_import_set_hook(fx->import, second_click, &s);
	g_assert_true(axis_books_take_back(fx->books, book, "root", &said, &error));
	g_assert_no_error(error);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_nonnull(s.thread);
	g_thread_join(s.thread);
	g_assert_cmpstr(said, ==, "Taken back: the file is in the recycle folder of its disk, and the book is wanted "
		"again.");
	/* The second: nothing to take back. */
	g_assert_false(s.ok);
	g_assert_error(s.error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&s.error);
	g_free(s.said);

	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'taken_back'"), ==, 1);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_WANTED);
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	recycled = taken_back_file(fx);
	g_assert_true(g_str_has_suffix(recycled, "/" INGEST "/" HANDED_NAME));
	g_assert_true(holds_the_book(fx, recycled));
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event WHERE book_id = %" G_GINT64_FORMAT, book);
	g_assert_true(g_str_has_suffix(kinds, ",handed_over,taken_back"));
}

/* A hook: the watch's turn comes while "Take it back" has moved the file
 * and not yet recorded it. */
typedef struct
{
	Fixture                  *fx;
	AxisBooksHandoverReport   report;
	guint                     seen;
} WatchMeanwhile;

static AxisImportHookVerdict
watch_meanwhile(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	WatchMeanwhile *w = data;
	g_autoptr(GError) error = NULL;

	if (g_strcmp0(step, "take_back_moved") != 0 || w->seen++ > 0)
		return AXIS_IMPORT_HOOK_GO;
	g_assert_true(axis_books_watch_handovers(w->fx->books, &w->report, &error));
	g_assert_no_error(error);
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * The watch looks while "Take it back" is under way: it passes the
 * hand-over by (its file is gone from the folder only because it is being
 * taken back), and the book is taken back, not taken.
 */
static void
test_handover_take_back_watched(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	WatchMeanwhile w;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	axis_test_db_exec(fx->t->db, "UPDATE book_handover SET next_look_at = now() - interval '1 second'");
	memset(&w, 0, sizeof(w));
	w.fx = fx;
	axis_import_set_hook(fx->import, watch_meanwhile, &w);
	g_assert_true(axis_books_take_back(fx->books, book, "root", &said, &error));
	g_assert_no_error(error);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(w.seen, ==, 1);
	g_assert_cmpuint(w.report.looked, ==, 0);
	g_assert_cmpuint(w.report.taken, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'taken_back'"), ==, 1);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_WANTED);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'handover_taken'"), ==, 0);
}

/* A hook: the record of "Take it back" fails once the file is moved. */
static AxisImportHookVerdict
record_fails(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	guint *seen = data;

	if (g_strcmp0(step, "take_back_moved") != 0 || (*seen)++ > 0)
		return AXIS_IMPORT_HOOK_GO;
	return AXIS_IMPORT_HOOK_FAIL;
}

/*
 * "Take it back" moves the file and cannot record it (the database lost,
 * Axis stopped): it says so and where the file is, the book is not said to
 * be taken back yet, and the recycle folder's row says where the file may
 * be.  The next "Take it back", or the watch's next look, finds the file in
 * the recycle folder and records it as taken back, its retention counted
 * from then; nothing says the application took it.
 */
static void
test_handover_take_back_cut_short(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *text = NULL;
	AxisBooksHandoverReport report;
	guint seen = 0;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	axis_import_set_hook(fx->import, record_fails, &seen);
	g_assert_false(axis_books_take_back(fx->books, book, "root", NULL, &error));
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE);
	g_assert_nonnull(strstr(error->message, "the file was moved into the recycle folder of its disk (.axis-recycle/"));
	g_assert_nonnull(strstr(error->message, "/" INGEST "/" HANDED_NAME "), and Axis could not record that: "));
	g_assert_nonnull(strstr(error->message, "records it as taken back then"));
	g_clear_error(&error);
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'handed'"), ==, 1);
	g_assert_cmpint(count_of(fx, "SELECT count(*) FROM import_recycle WHERE state = 'moving' AND import_id = %"
		G_GINT64_FORMAT, import), ==, 1);

	/* The next "Take it back": recorded. */
	g_assert_true(axis_books_take_back(fx->books, book, "root", &said, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(said, ==, "Taken back: the file is in the recycle folder of its disk, and the book is wanted "
		"again.");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'taken_back'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"
		" AND remove_after > now()"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'moving'"), ==, 0);
	recycled = taken_back_file(fx);
	g_assert_true(holds_the_book(fx, recycled));
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_WANTED);
	text = q(fx, "SELECT text FROM book_event WHERE book_id = %" G_GINT64_FORMAT " ORDER BY id DESC LIMIT 1", book);
	g_assert_nonnull(strstr(text, "Its record was cut short when it was moved, and is made now."));

	/* Again, and the watch's next look: recorded. */
	import = hand_again(fx, book);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	seen = 0;
	axis_import_set_hook(fx->import, record_fails, &seen);
	g_assert_false(axis_books_take_back(fx->books, book, "root", NULL, &error));
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE);
	g_clear_error(&error);
	report = watch_now(fx);
	g_assert_cmpuint(report.looked, ==, 1);
	g_assert_cmpuint(report.taken_back, ==, 1);
	g_assert_cmpuint(report.taken, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'taken_back'"), ==, 1);
	g_assert_cmpint(count_of(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND import_id = %"
		G_GINT64_FORMAT " AND remove_after > now()", import), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'moving'"), ==, 0);
	g_free(recycled);
	recycled = taken_back_file(fx);
	g_assert_true(holds_the_book(fx, recycled));
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_WANTED);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'handover_taken'"), ==, 0);
}

/*
 * "Take it back" finds the file at its name with the inode and the size
 * Axis handed over, and other content (the application, or a person, wrote
 * it over in place): not the file handed over, so the application took it,
 * and nothing is moved.
 */
static void
test_handover_take_back_other_content(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *handed = NULL;
	struct stat before;
	struct stat after;
	guchar last = 0;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);
	gint fd;

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	handed = on_disk(fx, HANDED);
	g_assert_cmpint(g_lstat(handed, &before), ==, 0);
	fd = g_open(handed, O_RDWR, 0);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pread(fd, &last, 1, before.st_size - 1), ==, 1);
	last ^= 0xff;
	g_assert_cmpint(pwrite(fd, &last, 1, before.st_size - 1), ==, 1);
	g_assert_cmpint(close(fd), ==, 0);
	g_assert_cmpint(g_lstat(handed, &after), ==, 0);
	g_assert_cmpuint((guint64)after.st_ino, ==, (guint64)before.st_ino);
	g_assert_cmpint(after.st_size, ==, before.st_size);

	g_assert_true(axis_books_take_back(fx->books, book, "root", &said, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(said, ==, "The file was no longer in the ingest folder as Axis wrote it: the library application "
		"took it, and the book is Handed over.");
	g_assert_true(g_file_test(handed, G_FILE_TEST_IS_REGULAR));
	g_assert_false(holds_the_book(fx, HANDED));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'taken'"), ==, 1);
	g_assert_cmpint(state_of(fx, book, NULL), ==, AXIS_BOOK_HANDED_OVER);
}

/* A hook: the download's file is written over (one byte) once the hand-over
 * began, and its name removed once the copy has the file open; and whether
 * the run reached "handover-copied". */
typedef struct
{
	Fixture *fx;
	guint    changed;
	guint    gone;
	guint    copied;
} ChangedThenGone;

static AxisImportHookVerdict
changed_then_gone(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	ChangedThenGone *c = data;
	g_autofree gchar *path = on_disk(c->fx, DOWNLOADED);

	if (g_strcmp0(step, "handover-temp") == 0 && c->changed == 0) {
		gint fd = g_open(path, O_WRONLY, 0);

		c->changed++;
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(pwrite(fd, "X", 1, 100), ==, 1);
		g_assert_cmpint(close(fd), ==, 0);
	}
	if (g_strcmp0(step, "handover-copying") == 0 && c->gone == 0) {
		c->gone++;
		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	if (g_strcmp0(step, "handover-copied") == 0)
		c->copied++;
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * The download's file changed after it was checked, and its name is gone
 * by the time the copy is verified: the copy, not the file that was
 * checked, is removed from the work area and never recorded as copied;
 * nothing is handed over, then or after a retry.
 */
static void
test_handover_changed_copy(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	AxisImportReport report;
	ChangedThenGone c;
	gint64 root = 0;
	gint64 import = 0;

	(void)handed_saltmere(fx, &root, &import);
	memset(&c, 0, sizeof(c));
	c.fx = fx;
	axis_import_set_hook(fx->import, changed_then_gone, &c);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run(fx->import, import, NULL, &report, &error));
	g_assert_no_error(error);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(c.changed, ==, 1);
	g_assert_cmpuint(c.gone, ==, 1);
	g_assert_cmpuint(c.copied, ==, 0);
	g_assert_cmpstr(report.state, ==, "blocked");
	text = import_state(fx, import);
	g_assert_cmpstr(text, ==, "blocked copy_changed: Axis did not hand the book to the ingest folder Reader inbox "
		"(folder " INGEST " on disk Disk one): The book's file changed after it was checked: its copy is not the file "
		"that was checked. Nothing was written in the folder, and Axis removed its copy from the work area. The "
		"download's file is no longer there to read again: dismiss the import, or retry it once the file is back.");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover"), ==, 0);

	retry(fx, import);
	g_assert_cmpstr(run_import(fx, import), !=, "imported");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 0);
}

/* A hook: the download's file removed at @at, once. */
typedef struct
{
	Fixture     *fx;
	const gchar *at;
	guint        seen;
} GoneAt;

static AxisImportHookVerdict
source_gone_at(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	GoneAt *g = data;

	if (g_strcmp0(step, g->at) == 0 && g->seen == 0) {
		g_autofree gchar *path = on_disk(g->fx, DOWNLOADED);

		g->seen++;
		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * The download's file is gone once the hand-over began, before it was
 * copied: the import is blocked saying so, nothing is written in the folder
 * and nothing is left in the work area or recorded.
 */
static void
test_handover_source_gone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	GoneAt g;
	gint64 root = 0;
	gint64 import = 0;

	(void)handed_saltmere(fx, &root, &import);
	g.fx = fx;
	g.at = "handover-temp";
	g.seen = 0;
	axis_import_set_hook(fx->import, source_gone_at, &g);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(g.seen, ==, 1);
	text = import_state(fx, import);
	g_assert_cmpstr(text, ==, "blocked source_problem: Axis did not hand the book to the ingest folder Reader inbox "
		"(folder " INGEST " on disk Disk one): the download's file is no longer there as it was checked, so no verified "
		"copy of it could be made. The download's file is no longer the one that was found (it was changed, moved or "
		"replaced). Nothing was written in the folder. Check the download, then retry the import; or dismiss it.");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 0);
}

/*
 * An ingest folder is not removed from Axis while a book is being handed
 * into it (the import says which book); one gone all the same (removed by
 * hand, or by an older Axis) does not block the hand-over for good: it is
 * finished and recorded with no folder.
 */
static void
test_handover_folder_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *kept = on_disk(fx, "books-kept");
	g_autofree gchar *sql = NULL;
	g_autofree gchar *record = NULL;
	gint64 root = 0;
	gint64 other = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	crash_run(fx, import, "handover-handed");
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_false(axis_storage_remove_root(fx->t->storage, root, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_cmpstr(error->message, ==, "Axis is handing The Saltmere Ledger by Ann Example to this ingest folder, and "
		"records the hand-over in it. Let its import finish, or dismiss it under Imports, then remove the folder.");
	g_clear_error(&error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_root WHERE mode = 'handover'"), ==, 1);

	/* Gone all the same; the book's folder now another. */
	sql = g_strdup_printf("DELETE FROM library_root WHERE id = %" G_GINT64_FORMAT, root);
	axis_test_db_exec(fx->t->db, sql);
	g_assert_cmpint(g_mkdir_with_parents(kept, 0755), ==, 0);
	g_assert_true(axis_storage_add_root(fx->t->storage, fx->volume_id, "books-kept", AXIS_MEDIA_BOOKS, "Kept", &other,
		&error));
	g_assert_no_error(error);
	g_free(sql);
	sql = g_strdup_printf("UPDATE book SET root_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, other, book);
	axis_test_db_exec(fx->t->db, sql);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	record = handover_record(fx);
	g_assert_cmpstr(record, ==, "handed|none|" INGEST "|" INGEST);
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpuint(entries(fx, "books-kept"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover WHERE step = 'recorded'"), ==, 1);
}

/*
 * An ingest folder at or under Axis's work area or recycle folder, or any
 * other folder whose name begins with .axis-, at any depth, is refused, when
 * it is added; so is a folder Axis keeps there (stage 2c, review S4).
 */
static void
test_handover_axis_folders(Fixture *fx, gconstpointer data)
{
	static const gchar *const refused[] = { ".axis-work", ".axis-work/inbox", ".axis-recycle", ".axis-recycle/inbox",
		"books/.axis-work", "books/.axis-recycle/inbox", ".axis-converted", "books/.axis-other/inbox", NULL };
	g_autoptr(GError) error = NULL;
	guint i;
	gint64 root = 0;

	for (i = 0; refused[i] != NULL; i++) {
		g_autofree gchar *dir = on_disk(fx, refused[i]);

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_false(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, refused[i], AXIS_MEDIA_BOOKS, "Inbox",
			AXIS_ROOT_MODE_HANDOVER, &root, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_assert_nonnull(strstr(error->message, "Axis keeps its own files in folders whose names begin with .axis-, and "
			"a library folder cannot be one of them or inside one."));
		g_clear_error(&error);
		/* Nor a folder Axis keeps. */
		g_assert_false(axis_storage_add_root(fx->t->storage, fx->volume_id, refused[i], AXIS_MEDIA_BOOKS, "Inbox",
			&root, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_root"), ==, 0);

	/* One named axis-books is taken. */
	{
		g_autofree gchar *dir = on_disk(fx, "axis-books");

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "axis-books", AXIS_MEDIA_BOOKS,
			"Inbox", AXIS_ROOT_MODE_HANDOVER, &root, &error));
		g_assert_no_error(error);
	}
}

/*
 * The check of the book's file made no SHA-256 of it (it could not be read
 * whole): nothing is copied or handed over, the import tries again, and
 * hands it over once the file is read whole.
 */
static void
test_handover_no_checksum(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	const gchar *state;
	gint64 root = 0;
	gint64 import = 0;

	(void)handed_saltmere(fx, &root, &import);
	axis_import_test_book_no_checksum(TRUE);
	state = run_import(fx, import);
	axis_import_test_book_no_checksum(FALSE);
	g_assert_cmpstr(state, ==, "waiting");
	text = import_state(fx, import);
	g_assert_cmpstr(text, ==, "waiting place_failed: Handing the book to the ingest folder Reader inbox (folder " INGEST
		" on disk Disk one) failed: The check of the book's file could not read it whole, so Axis has no SHA-256 to "
		"verify a copy against, and it hands over only a verified copy. Nothing was written in the folder. Axis tries "
		"again in a minute (1 of 3 tries).");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover"), ==, 0);

	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpint(query_int(fx, "SELECT length(sha256) FROM book_handover"), ==, 64);
}

/* A hook of the hand-over's rename: the library application takes the file
 * at once; another program then puts @put at its name, when not %NULL. */
typedef struct
{
	const gchar *put;
	guint        seen;
} TakenAtOnce;

static void
taken_at_once(
	gint         dir,
	const gchar *name,
	gpointer     data
){
	TakenAtOnce *t = data;

	t->seen++;
	g_assert_cmpint(unlinkat(dir, name, 0), ==, 0);
	if (t->put != NULL) {
		gint fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);

		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(write(fd, t->put, strlen(t->put)), ==, (gssize)strlen(t->put));
		g_assert_cmpint(close(fd), ==, 0);
	}
}

/*
 * The application takes the file the moment it has its name, and another
 * file may be at that name by the time Axis could look: the rename the
 * kernel made is the hand-over, recorded as made; nothing at the name is
 * looked at, moved or removed, with RENAME_NOREPLACE and where the
 * filesystem has none (a link, then the work area's name removed).  And a
 * run cut short between that link and that removal: the next run removes
 * the second name in the work area.
 */
static void
test_handover_taken_at_once(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *handed = NULL;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);
	guint round;

	handed = on_disk(fx, HANDED);
	for (round = 0; round < 4; round++) {
		const gchar *put = round % 2 == 1 ? "another program's file" : NULL;
		const gchar *state;
		TakenAtOnce t;

		if (round > 0)
			import = hand_again(fx, book);
		t.put = put;
		t.seen = 0;
		axis_volume_write_test_hand_over_no_noreplace(round >= 2);
		axis_volume_write_test_hand_over_hook(taken_at_once, &t);
		state = run_import(fx, import);
		axis_volume_write_test_hand_over_hook(NULL, NULL);
		axis_volume_write_test_hand_over_no_noreplace(FALSE);
		g_assert_cmpuint(t.seen, ==, 1);
		g_assert_cmpstr(state, ==, "imported");
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover WHERE state = 'handed'"), ==, 1);
		g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
		g_assert_true(holds_the_book(fx, DOWNLOADED));
		if (put != NULL) {
			g_autofree gchar *after = NULL;

			g_assert_true(g_file_get_contents(handed, &after, NULL, &error));
			g_assert_cmpstr(after, ==, put);
		} else {
			g_assert_cmpuint(entries(fx, INGEST), ==, 0);
		}
		g_assert_cmpuint(watch_now(fx).taken, ==, 1);
	}

	/* The link made, its removal of the work area's name cut short. */
	import = hand_again(fx, book);
	crash_run(fx, import, "handover-copied");
	{
		g_autofree gchar *work = work_file(import);
		g_autofree gchar *path = on_disk(fx, work);
		struct stat st;

		g_assert_cmpint(link(path, handed), ==, 0);
		g_assert_cmpstr(run_import(fx, import), ==, "imported");
		g_assert_cmpint(g_lstat(handed, &st), ==, 0);
		g_assert_cmpint(st.st_nlink, ==, 1);
		g_assert_true(holds_the_book(fx, HANDED));
		g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
		g_assert_cmpint(query_int(fx, "SELECT inode FROM book_handover"), ==, (gint64)st.st_ino);
	}
}

/*
 * A run taken up again after the copy was verified cannot look where the
 * copy is (the work area unreadable, or gone): nothing is concluded, the
 * hand-over is not recorded and the download's file is not removed; the
 * import looks again.
 */
static void
test_handover_cannot_look(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *work_dir = NULL;
	g_autofree gchar *work = NULL;
	g_autofree gchar *text = NULL;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);
	guint removals;

	work_dir = on_disk(fx, ".axis-work");

	/* Not searchable (root may look anywhere: not tried as root). */
	if (geteuid() != 0) {
		crash_run(fx, import, "handover-copied");
		g_assert_cmpint(g_chmod(work_dir, 0600), ==, 0);
		g_assert_cmpstr(run_import(fx, import), ==, "waiting");
		g_assert_cmpint(g_chmod(work_dir, 0700), ==, 0);
		text = import_state(fx, import);
		g_assert_nonnull(strstr(text, "waiting file_unreadable: Axis cannot tell whether the book was handed to the "
			"ingest folder Reader inbox (folder " INGEST " on disk Disk one): its verified copy in the work area "
			".axis-work of disk Disk one cannot be looked at ("));
		g_assert_nonnull(strstr(text, "). Nothing was removed, and nothing is handed over or recorded until Axis can "
			"look. Axis looks again in a minute (1 of 3 tries)."));
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 0);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover WHERE step = 'copied'"), ==, 1);
		g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
		g_assert_cmpstr(run_import(fx, import), ==, "imported");
		g_assert_true(holds_the_book(fx, HANDED));
		import = hand_again(fx, book);
	}

	/* Gone, with the copy in it. */
	removals = axis_test_download_fake_count(fx->fake, "remove", NULL);
	crash_run(fx, import, "handover-copied");
	work = work_file(import);
	{
		g_autofree gchar *path = on_disk(fx, work);

		g_assert_cmpint(g_unlink(path), ==, 0);
		g_assert_cmpint(g_rmdir(work_dir), ==, 0);
	}
	g_assert_cmpstr(run_import(fx, import), ==, "waiting");
	g_free(text);
	text = import_state(fx, import);
	g_assert_cmpstr(text, ==, "waiting file_unreadable: Axis cannot tell whether the book was handed to the ingest "
		"folder Reader inbox (folder " INGEST " on disk Disk one): the work area .axis-work of disk Disk one, where its "
		"verified copy was, is not there. Nothing was removed, and nothing is handed over or recorded until Axis can "
		"look. Axis looks again in a minute (1 of 3 tries).");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_handover WHERE step = 'copied'"), ==, 1);
	g_assert_true(holds_the_book(fx, DOWNLOADED));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, removals);
}

/* A hook: the book's folder made the kind @to at @at, once (a person
 * changes it on the folder's page). */
typedef struct
{
	Fixture      *fx;
	gint64        root;
	AxisRootMode  to;
	guint         seen;
} ChangeKind;

static AxisImportHookVerdict
change_kind(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	ChangeKind *c = data;
	g_autoptr(GError) error = NULL;

	if (g_strcmp0(step, "decided") != 0 || c->seen++ > 0)
		return AXIS_IMPORT_HOOK_GO;
	g_assert_true(axis_storage_set_root_mode(c->fx->t->storage, c->root, c->to, &error));
	g_assert_no_error(error);
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * The kind of the book's folder changed after its import read it and
 * before it wrote anything: nothing is written (a book is never filed
 * Author/Title in an ingest folder, nor handed to a folder Axis keeps), and
 * the next run takes the folder as it is now.
 */
static void
test_handover_kind_changed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	ChangeKind c;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = saltmere_ingest(fx, fx->volume_id, fx->disk, &root);

	/* A folder Axis keeps, made an ingest folder. */
	g_assert_true(axis_storage_set_root_mode(fx->t->storage, root, AXIS_ROOT_MODE_KEEP, &error));
	g_assert_no_error(error);
	import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	c.fx = fx;
	c.root = root;
	c.to = AXIS_ROOT_MODE_HANDOVER;
	c.seen = 0;
	axis_import_set_hook(fx->import, change_kind, &c);
	g_assert_cmpstr(run_import(fx, import), ==, "waiting");
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(c.seen, >=, 1);
	text = import_state(fx, import);
	g_assert_cmpstr(text, ==, "waiting folder_changed: The library folder Reader inbox changed its kind (it is now an "
		"ingest folder that a library application watches) as this import began: nothing was written there. Axis "
		"begins again in a minute, as the folder is now.");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 0);

	/* An ingest folder, made one Axis keeps. */
	import = hand_again(fx, book);
	c.to = AXIS_ROOT_MODE_KEEP;
	c.seen = 0;
	axis_import_set_hook(fx->import, change_kind, &c);
	g_assert_cmpstr(run_import(fx, import), ==, "waiting");
	axis_import_set_hook(fx->import, NULL, NULL);
	g_free(text);
	text = import_state(fx, import);
	g_assert_cmpstr(text, ==, "waiting folder_changed: The library folder Reader inbox changed its kind (it is now a "
		"folder Axis keeps itself) as this import began: nothing was written there. Axis begins again in a minute, as "
		"the folder is now.");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(count_of(fx, "SELECT count(*) FROM import_handover WHERE import_id = %" G_GINT64_FORMAT, import),
		==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_handover"), ==, 0);
	g_assert_cmpuint(entries(fx, INGEST), ==, 1);
	g_assert_false(holds_the_book(fx, HANDED));
}

/*
 * The work area after a run was cut short: a file at the work file's name
 * that is not the verified copy is left as it is, whatever its inode is, and
 * a retry says so again (not that the folder is reached through a link), in
 * a work area where Axis could remove it or one where it could not.
 */
static void
test_handover_work_area(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *work = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *expected = NULL;
	gint64 root = 0;
	gint64 import = 0;
	gint64 book = handed_saltmere(fx, &root, &import);

	/* Another file, and retried before it is moved away. */
	crash_run(fx, import, "handover-copied");
	work = work_file(import);
	path = on_disk(fx, work);
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_true(g_file_set_contents(path, "not Axis's", -1, &error));
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	retry(fx, import);
	g_assert_cmpstr(run_import(fx, import), ==, "blocked");
	text = import_state(fx, import);
	expected = g_strdup_printf("blocked copy_changed: Axis did not hand " HANDED_TITLE " to the ingest folder Reader "
		"inbox (folder " INGEST " on disk Disk one): the file at .axis-work/.axis-partial-%" G_GINT64_FORMAT " in the "
		"work area of disk Disk one is not the copy Axis verified. Axis left it as it is and wrote nothing in the "
		"ingest folder. Remove or move that file, then retry the import (it starts afresh from the download's file, if "
		"that is still there); or dismiss it.", import);
	g_assert_cmpstr(text, ==, expected);
	g_assert_true(g_file_get_contents(path, &after, NULL, &error));
	g_assert_cmpstr(after, ==, "not Axis's");
	g_assert_cmpuint(entries(fx, INGEST), ==, 0);
	g_assert_cmpint(g_unlink(path), ==, 0);
	retry(fx, import);
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_true(holds_the_book(fx, HANDED));

	/* The copy written over in place, in a work area where nothing can be
	 * removed (root may remove anywhere: not tried as root): the same, and
	 * nothing is tried that could fail. */
	if (geteuid() != 0) {
		g_autofree gchar *work_dir = on_disk(fx, ".axis-work");
		gint fd;

		import = hand_again(fx, book);
		crash_run(fx, import, "handover-copied");
		g_free(work);
		g_free(path);
		work = work_file(import);
		path = on_disk(fx, work);
		fd = g_open(path, O_WRONLY, 0);
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(write(fd, "XX", 2), ==, 2);
		g_assert_cmpint(close(fd), ==, 0);
		g_assert_cmpint(g_chmod(work_dir, 0500), ==, 0);
		g_assert_cmpstr(run_import(fx, import), ==, "blocked");
		g_assert_cmpint(g_chmod(work_dir, 0700), ==, 0);
		g_free(text);
		text = import_state(fx, import);
		g_free(expected);
		expected = g_strdup_printf("blocked copy_changed: Axis did not hand " HANDED_TITLE " to the ingest folder Reader "
			"inbox (folder " INGEST " on disk Disk one): the file at .axis-work/.axis-partial-%" G_GINT64_FORMAT " in "
			"the work area of disk Disk one is not the copy Axis verified.", import);
		g_assert_true(g_str_has_prefix(text, expected));
		g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS));
		g_assert_true(holds_the_book(fx, DOWNLOADED));
		g_assert_cmpuint(entries(fx, INGEST), ==, 0);
		g_assert_cmpint(g_unlink(path), ==, 0);
		retry(fx, import);
		g_assert_cmpstr(run_import(fx, import), ==, "imported");
		g_assert_true(holds_the_book(fx, HANDED));
		g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	}
}

/* ── On another filesystem (a namespace of the test's own) ─────── */

static gboolean
namespaces_available(void)
{
	pid_t pid = fork();
	gint status = 0;

	if (pid == 0)
		_exit(unshare(CLONE_NEWUSER | CLONE_NEWNS) == 0 ? 0 : 1);
	if (pid < 0 || waitpid(pid, &status, 0) != pid)
		return FALSE;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void
write_proc(
	const gchar *path,
	const gchar *text
){
	gint fd = open(path, O_WRONLY | O_CLOEXEC);

	if (fd < 0)
		g_error("open %s: %s", path, g_strerror(errno));
	if (write(fd, text, strlen(text)) != (gssize)strlen(text))
		g_error("write %s: %s", path, g_strerror(errno));
	close(fd);
}

/* The child's own user and mount namespaces (as test-import-mounts.c's):
 * nothing is mounted on the host. */
static void
enter_namespace(void)
{
	g_autofree gchar *uid_map = g_strdup_printf("0 %u 1\n", (guint)getuid());
	g_autofree gchar *gid_map = g_strdup_printf("0 %u 1\n", (guint)getgid());

	if (prctl(PR_SET_DUMPABLE, 1, 0, 0, 0) != 0)
		g_error("prctl: %s", g_strerror(errno));
	if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0)
		g_error("unshare: %s", g_strerror(errno));
	write_proc("/proc/self/setgroups", "deny");
	write_proc("/proc/self/uid_map", uid_map);
	write_proc("/proc/self/gid_map", gid_map);
	g_assert_cmpint(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL), ==, 0);
}

/*
 * The download on one filesystem and the ingest folder on another (a small
 * tmpfs): the book's copy is written in the work area of the ingest
 * folder's disk, verified there and renamed into the folder, the download's
 * file left as it was.  The ingest folder's disk full (a real full tmpfs):
 * the import waits, and nothing is written.
 */
static void
other_filesystem_body(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *tmp = g_dir_make_tmp("axis-books-handover-XXXXXX", &error);
	g_autofree gchar *disk = NULL;
	g_autofree gchar *filler = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *handed = NULL;
	g_autofree gchar *work = NULL;
	Fixture fixture;
	Fixture *fx = &fixture;
	struct stat st;
	gint64 volume;
	gint64 root = 0;
	gint64 book;
	gint64 import;
	gint fd;

	g_assert_no_error(error);
	disk = g_build_filename(tmp, "disk2", NULL);
	g_assert_cmpint(g_mkdir(disk, 0755), ==, 0);
	if (mount("axis-test", disk, "tmpfs", 0, "size=1m,mode=0755") != 0)
		g_error("mount tmpfs on %s: %s", disk, g_strerror(errno));
	{
		g_autofree gchar *readme = g_build_filename(disk, "readme.txt", NULL);

		g_assert_true(g_file_set_contents(readme, "this disk holds books\n", -1, &error));
	}
	fixture_setup(fx, NULL);
	if (fx->t == NULL) {
		fixture_teardown(fx, NULL);
		return;
	}
	volume = axis_test_library_add_volume(fx->t, disk, "Disk two");
	book = saltmere_ingest(fx, volume, disk, &root);
	import = arrive(fx, book, "fuzz-book-epub", "ok-saltmere", "The Saltmere Ledger.epub");
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "0", &error));
	g_assert_no_error(error);

	/* Full: a file of the owner's fills the disk. */
	filler = g_build_filename(disk, "filler.bin", NULL);
	fd = g_open(filler, O_WRONLY | O_CREAT | O_EXCL, 0644);
	g_assert_cmpint(fd, >=, 0);
	{
		gchar block[4096];

		memset(block, 'f', sizeof(block));
		while (write(fd, block, sizeof(block)) > 0)
			;
	}
	g_assert_cmpint(close(fd), ==, 0);
	g_assert_cmpstr(run_import(fx, import), ==, "waiting");
	text = import_state(fx, import);
	g_assert_nonnull(strstr(text, "waiting no_space: Disk two, where the ingest folder Reader inbox is, has "));
	handed = g_build_filename(disk, HANDED, NULL);
	g_assert_false(g_file_test(handed, G_FILE_TEST_EXISTS));
	{
		g_autofree gchar *folder = g_build_filename(disk, INGEST, NULL);
		g_autoptr(GDir) dir = g_dir_open(folder, 0, NULL);

		g_assert_nonnull(dir);
		g_assert_null(g_dir_read_name(dir));
	}
	g_assert_cmpint(g_unlink(filler), ==, 0);

	/* Room again: copied across, verified, renamed in. */
	g_assert_cmpstr(run_import(fx, import), ==, "imported");
	g_assert_cmpint(g_lstat(handed, &st), ==, 0);
	g_assert_cmpint(st.st_mode & 0777, ==, 0644);
	{
		g_autofree gchar *original = NULL;
		g_autofree gchar *placed = NULL;
		gsize original_length = 0;
		gsize placed_length = 0;

		g_assert_true(g_file_get_contents(CORPUS "fuzz-book-epub/ok-saltmere", &original, &original_length, &error));
		g_assert_true(g_file_get_contents(handed, &placed, &placed_length, &error));
		g_assert_cmpuint(placed_length, ==, original_length);
		g_assert_cmpint(memcmp(original, placed, original_length), ==, 0);
	}
	g_assert_true(holds_the_book(fx, DOWNLOADED));
	work = g_build_filename(disk, ".axis-work", NULL);
	{
		g_autoptr(GDir) dir = g_dir_open(work, 0, NULL);

		g_assert_nonnull(dir);
		g_assert_null(g_dir_read_name(dir));
	}
	g_assert_cmpuint(entries(fx, ".axis-work"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT inode FROM book_handover"), ==, (gint64)st.st_ino);
	fixture_teardown(fx, NULL);
	(void)umount2(disk, MNT_DETACH);
	(void)g_rmdir(disk);
	(void)g_rmdir(tmp);
}

static void
test_handover_other_filesystem(void)
{
	if (g_test_subprocess()) {
		enter_namespace();
		other_filesystem_body();
		return;
	}
	if (!namespaces_available()) {
		g_test_skip("unprivileged user and mount namespaces are not available here");
		return;
	}
	if (g_getenv("AXIS_TEST_DATABASE_URL") == NULL && g_strcmp0(g_getenv("AXIS_SKIP_DB_TESTS"), "1") == 0) {
		g_test_skip("AXIS_SKIP_DB_TESTS=1");
		return;
	}
	g_test_trap_subprocess(NULL, 120 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_INHERIT_STDERR);
	g_test_trap_assert_passed();
}

/* ── Review of stage 3 ──────────────────────────────────────────── */

/* The files of @book in its Books folder, by name, linked as a person
 * linked them; the folder scanned first. */
static void
kept_copies(
	Fixture            *fx,
	gint64              book,
	const gchar *const *names
){
	g_autofree gchar *root_text = q(fx, "SELECT root_id FROM book WHERE id = %" G_GINT64_FORMAT, book);
	gint64 root = g_ascii_strtoll(root_text, NULL, 10);
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		g_autofree gchar *path = g_build_filename(fx->disk, "books", "Ann Example", "The Saltmere Ledger", names[i],
			NULL);
		g_autoptr(GByteArray) epub = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 4000,
			(gchar)('a' + i));
		g_autoptr(GError) error = NULL;
		g_autofree gchar *dir = g_path_get_dirname(path);

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_true(g_file_set_contents(path, (const gchar *)epub->data, (gssize)epub->len, &error));
		g_assert_no_error(error);
	}
	{
		g_autoptr(AxisScanResult) result = axis_test_library_scan_expect(fx->t, root, AXIS_SCAN_COMPLETE,
			AXIS_SCAN_REASON_NONE);

		g_assert_nonnull(result);
	}
	g_free(q(fx, "INSERT INTO book_file (book_id, file_id, format, size_bytes, came) SELECT %" G_GINT64_FORMAT
		", id, 'epub', size, 'hand' FROM library_file WHERE root_id = %" G_GINT64_FORMAT " ORDER BY rel_path"
		" RETURNING id", book, root));
}

static gint64
kept_file_id(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *sql = g_strdup_printf("SELECT id FROM library_file WHERE rel_path = 'Ann Example/The Saltmere"
		" Ledger/%s'", name);

	return query_int(fx, sql);
}

/* Duplicates of books: "Delete this file" on a book file's page deletes a
 * copy only while another file of the book stays, and the page says which
 * stays and that nothing is searched for.  The last file is never deleted
 * from there, nor by two pages that each delete one of the last two
 * copies. */
static void
test_delete_keeps_a_file(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "one.epub", "three.epub", "two.epub", NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisImportDupGroup) first = NULL;
	g_autoptr(AxisImportDupGroup) tab_a = NULL;
	g_autoptr(AxisImportDupGroup) tab_b = NULL;
	g_autoptr(AxisImportDupGroup) done = NULL;
	g_autoptr(AxisImportDupGroup) done_a = NULL;
	g_autoptr(AxisImportDupGroup) refused_group = NULL;
	g_autoptr(AxisImportDupGroup) last = NULL;
	g_autofree gchar *refusal = NULL;
	AxisImportDupOutcome outcome;
	gint64 book;

	switch_on(fx);
	book = add_with_folder(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
	kept_copies(fx, book, names);

	/* Three copies: the first goes, and the page said which stays. */
	g_assert_true(axis_import_file_delete_review(fx->import, kept_file_id(fx, "one.epub"), NULL, NULL, &first,
		&error));
	g_assert_no_error(error);
	g_assert_nonnull(first);
	g_assert_null(first->busy);
	g_assert_cmpstr(first->stays, ==, "The Saltmere Ledger by Ann Example keeps its other files: Ann Example/The "
		"Saltmere Ledger/three.epub, in the library folder books on the disk Disk one, and one more. So the book "
		"stays in the library, and Axis searches for nothing.");
	g_assert_true(axis_import_file_delete(fx->import, kept_file_id(fx, "one.epub"), first->digest, FALSE, "alice",
		NULL, NULL, &outcome, &refusal, &done, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_DUP_DONE);

	/* Two copies, each on a page of its own: one goes, the other stays. */
	g_assert_true(axis_import_file_delete_review(fx->import, kept_file_id(fx, "three.epub"), NULL, NULL, &tab_a,
		&error));
	g_assert_true(axis_import_file_delete_review(fx->import, kept_file_id(fx, "two.epub"), NULL, NULL, &tab_b,
		&error));
	g_assert_no_error(error);
	g_assert_null(tab_a->busy);
	g_assert_null(tab_b->busy);
	g_assert_nonnull(strstr(tab_b->stays, "keeps its other file: Ann Example/The Saltmere Ledger/three.epub,"));
	g_assert_true(axis_import_file_delete(fx->import, kept_file_id(fx, "three.epub"), tab_a->digest, FALSE, "alice",
		NULL, NULL, &outcome, &refusal, &done_a, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_DUP_DONE);
	g_assert_true(axis_import_file_delete(fx->import, kept_file_id(fx, "two.epub"), tab_b->digest, FALSE, "alice",
		NULL, NULL, &outcome, &refusal, &refused_group, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_cmpstr(refusal, ==, "This is the last file of The Saltmere Ledger by Ann Example that Axis has, so Axis "
		"does not delete it from here: the book would be left with no file. To be rid of the book, remove it on its "
		"page.");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file bf JOIN library_file f ON f.id = bf.file_id"
		" WHERE f.state = 'present'"), ==, 1);
	{
		g_autofree gchar *kept = g_build_filename(fx->disk, "books", "Ann Example", "The Saltmere Ledger", "two.epub",
			NULL);

		g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS));
	}

	/* Its page says so, and offers no deletion. */
	g_assert_true(axis_import_file_delete_review(fx->import, kept_file_id(fx, "two.epub"), NULL, NULL, &last,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(last->busy, ==, "This is the last file of The Saltmere Ledger by Ann Example that Axis has, so Axis "
		"does not delete it from here: the book would be left with no file. To be rid of the book, remove it on its "
		"page.");
	g_assert_null(last->stays);
	(void)data;
}

/* (Attack on Books, part A, finding 4.)  "Delete this file" deletes a copy
 * only while another file of the book is seen on its disk now, not only
 * listed by the library's index: a book has one.epub and two.epub, and
 * two.epub is taken away before a scan.  The page of one.epub does not say
 * that two.epub stays, offers no deletion, and the deletion is refused; and
 * the same while the other one is there again. */
static void
test_delete_keeps_a_seen_file(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "one.epub", "two.epub", NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisImportDupGroup) page = NULL;
	g_autoptr(AxisImportDupGroup) done = NULL;
	g_autoptr(AxisImportDupGroup) again = NULL;
	g_autoptr(AxisImportDupGroup) back = NULL;
	g_autoptr(AxisImportDupGroup) gone = NULL;
	g_autofree gchar *refusal = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *away = NULL;
	AxisImportDupOutcome outcome;
	gint64 book;

	switch_on(fx);
	book = add_with_folder(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
	kept_copies(fx, book, names);
	one = on_disk(fx, "books/Ann Example/The Saltmere Ledger/one.epub");
	two = on_disk(fx, "books/Ann Example/The Saltmere Ledger/two.epub");
	away = on_disk(fx, "two.epub.away");
	/* A page read while both are there, and two.epub taken away after. */
	g_assert_true(axis_import_file_delete_review(fx->import, kept_file_id(fx, "one.epub"), NULL, NULL, &page, &error));
	g_assert_no_error(error);
	g_assert_nonnull(strstr(page->stays, "keeps its other file: Ann Example/The Saltmere Ledger/two.epub,"));
	g_assert_cmpint(g_rename(two, away), ==, 0);
	g_assert_true(axis_import_file_delete(fx->import, kept_file_id(fx, "one.epub"), page->digest, FALSE, "alice", NULL,
		NULL, &outcome, &refusal, &done, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "Axis cannot see the book's other file on its disk now (Ann Example/The Saltmere "
		"Ledger/two.epub, in the library folder books on the disk Disk one), so this one may be the only one there "
		"is, and Axis does not delete it. Scan the library, then look again."));
	g_assert_true(g_file_test(one, G_FILE_TEST_EXISTS));
	/* Its page says so, and offers no deletion. */
	g_assert_true(axis_import_file_delete_review(fx->import, kept_file_id(fx, "one.epub"), NULL, NULL, &again, &error));
	g_assert_no_error(error);
	g_assert_null(again->stays);
	g_assert_nonnull(strstr(again->busy, "Axis cannot see the book's other file on its disk now"));
	/* Back at its place: one.epub can go. */
	g_assert_cmpint(g_rename(away, two), ==, 0);
	g_assert_true(axis_import_file_delete_review(fx->import, kept_file_id(fx, "one.epub"), NULL, NULL, &back, &error));
	g_assert_no_error(error);
	g_assert_nonnull(back->stays);
	g_clear_pointer(&refusal, g_free);
	g_assert_true(axis_import_file_delete(fx->import, kept_file_id(fx, "one.epub"), back->digest, FALSE, "alice", NULL,
		NULL, &outcome, &refusal, &gone, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_DUP_DONE);
	g_assert_false(g_file_test(one, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(two, G_FILE_TEST_EXISTS));
	(void)data;
}

/* A book filed now gets names that Windows can show over a share: each
 * of < > " | ? * is "_", and no name ends in a dot or a space. */
static void
test_names_windows_can_show(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *author = NULL;
	g_autofree gchar *title = NULL;
	AxisDbConn *conn;
	gint64 book;

	switch_on(fx);
	book = add_with_folder(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
	g_free(q(fx, "UPDATE meta_title SET title = 'Who Keeps <the> \"Lantern\"? | A*B: Notes' WHERE id = (SELECT"
		" title_id FROM book WHERE id = %" G_GINT64_FORMAT ") RETURNING id", book));
	g_free(q(fx, "UPDATE meta_book_author SET name = 'Ann Example. ' WHERE id IN (SELECT c.author_id FROM"
		" meta_book_credit c JOIN book b ON b.title_id = c.title_id WHERE b.id = %" G_GINT64_FORMAT ") RETURNING id",
		book));
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_nonnull(conn);
	g_assert_true(axis_books_file_place(conn, book, &author, &title, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpstr(author, ==, "Ann Example");
	g_assert_cmpstr(title, ==, "Who Keeps _the_ _Lantern__ _ A_B - Notes");
	(void)data;
}

/* The title's part of @book's names, with its title and its year set to
 * @title and @year. */
static gchar *
named(
	Fixture     *fx,
	gint64       book,
	const gchar *title,
	gint         year
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *author = NULL;
	gchar *part = NULL;
	AxisDbConn *conn;

	g_free(q(fx, "UPDATE meta_title SET title = '%s', year = %d WHERE id = (SELECT title_id FROM book WHERE id = %"
		G_GINT64_FORMAT ") RETURNING id", title, year, book));
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_nonnull(conn);
	g_assert_true(axis_books_file_place(conn, book, &author, &part, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpstr(author, ==, "Ann Example");
	return part;
}

/* A book's names keep its subtitle, but for one that is only a publisher's
 * label; two books of one author have their year only when their whole names
 * are the same; a name that is cut ends after a word. */
static void
test_names_keep_the_subtitle(Fixture *fx, gconstpointer data)
{
	static const struct {
		const gchar *title;
		const gchar *name;
	} cases[] = {
		{ "2107: A Lantern Voyage", "2107 - A Lantern Voyage" },
		{ "Saltmere: The House of Copperfen", "Saltmere - The House of Copperfen" },
		{ "Saltmere: Book Two: Ashes", "Saltmere - Book Two - Ashes" },
		{ "The Saltmere Ledger", "The Saltmere Ledger" },
		{ "The Saltmere Ledger: A Novel", "The Saltmere Ledger" },
		{ "The Saltmere Ledger: a novel", "The Saltmere Ledger" },
		{ "Saltmere: Ashes: A Novel", "Saltmere - Ashes" },
		{ "The Saltmere Ledger: A Novel Way to Keep Accounts", "The Saltmere Ledger - A Novel Way to Keep Accounts" },
		{ ": A Novel", "- A Novel" },
		{ "The Lantern Year: How the Keepers of Forty Harbours Learned to Read the Weather, the Tides and One Another",
			"The Lantern Year - How the Keepers of Forty Harbours Learned to Read the Weather, the Tides and One" },
	};
	gint64 book;
	gint64 other;
	guint i;

	switch_on(fx);
	book = add_with_folder(fx, find_isbn(fx, AXIS_TEST_BOOKS_PAPERBACK));
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *name = named(fx, book, cases[i].title, 2019);

		g_assert_cmpstr(name, ==, cases[i].name);
		g_assert_cmpuint(strlen(name), <=, 100);
	}

	/* Another book of the same author. */
	g_free(q(fx, "WITH t AS (INSERT INTO meta_title (kind, title, provider, provider_id, year) VALUES"
		" ('book', 'Saltmere: Embers', 'openlibrary', 'OL9000078W', 2021)"
		" RETURNING id), c AS (INSERT INTO meta_book_credit (title_id, author_id, role, position)"
		" SELECT t.id, c.author_id, c.role, c.position FROM t, meta_book_credit c JOIN book b ON b.title_id = c.title_id"
		" WHERE b.id = %" G_GINT64_FORMAT " RETURNING 1) INSERT INTO book (title_id, profile_id, root_id)"
		" SELECT t.id, b.profile_id, b.root_id FROM t, book b WHERE b.id = %" G_GINT64_FORMAT " RETURNING id", book, book));
	other = query_int(fx, "SELECT max(id) FROM book");
	g_assert_cmpint(other, !=, book);
	{
		static const struct {
			const gchar *title;
			const gchar *other_title;
			const gchar *name;
			const gchar *other_name;
		} pairs[] = {
			/* One series, two subtitles: two names, without a year. */
			{ "Saltmere: Ashes", "Saltmere: Embers", "Saltmere - Ashes", "Saltmere - Embers" },
			{ "Saltmere", "Saltmere: Embers", "Saltmere", "Saltmere - Embers" },
			/* The same name: both have their year. */
			{ "Saltmere: Embers", "saltmere: embers", "Saltmere - Embers (2019)", "saltmere - embers (2021)" },
			{ "Saltmere", "Saltmere: A Novel", "Saltmere (2019)", "Saltmere (2021)" },
			/* Long names with one beginning are cut to one name, and keep their year. */
			{ "The Lantern Year: How the Keepers of Forty Harbours Learned to Read the Weather, the Tides and One Another",
				"The Lantern Year: How the Keepers of Forty Harbours Learned to Read the Weather, the Tides and One Stranger",
				"The Lantern Year - How the Keepers of Forty Harbours Learned to Read the Weather (2019)",
				"The Lantern Year - How the Keepers of Forty Harbours Learned to Read the Weather (2021)" },
		};

		for (i = 0; i < G_N_ELEMENTS(pairs); i++) {
			g_autofree gchar *first = NULL;
			g_autofree gchar *second = NULL;

			g_free(named(fx, other, pairs[i].other_title, 2021));
			first = named(fx, book, pairs[i].title, 2019);
			second = named(fx, other, pairs[i].other_title, 2021);
			g_assert_cmpstr(first, ==, pairs[i].name);
			g_assert_cmpstr(second, ==, pairs[i].other_name);
		}
	}
	(void)data;
}

/* ── Covers of books whose record has none ──────────────────────── */

#define COVER_A "9780000007001"
#define COVER_B "9780000007018"
#define COVER_C "9780000007025"
#define COVER_D "9780000007032"

/* A stored work whose record is Hardcover's, with no cover and the editions
 * @isbns (separated by spaces; "" for none). */
static gint64
coverless(
	Fixture     *fx,
	guint        number,
	const gchar *title,
	const gchar *isbns
){
	g_autofree gchar *id = q(fx, "INSERT INTO meta_title (kind, title, provider, provider_id, detail_fetched_at) VALUES"
		" ('book', '%s', 'hardcover', '97%05u', now()) RETURNING id", title, number);

	g_assert_nonnull(id);
	g_free(q(fx, "INSERT INTO meta_external_id (title_id, kind, scheme, value) VALUES (%s, 'book', 'hardcover',"
		" '97%05u')", id, number));
	g_free(q(fx, "INSERT INTO meta_book_edition (title_id, isbn13) SELECT %s, i FROM unnest(string_to_array('%s', ' '))"
		" WITH ORDINALITY AS u (i, o) ORDER BY o", id, isbns));
	return g_ascii_strtoll(id, NULL, 10);
}

/* The same, managed. */
static gint64
coverless_book(
	Fixture     *fx,
	guint        number,
	const gchar *title,
	const gchar *isbns
){
	gint64 id = coverless(fx, number, title, isbns);

	g_free(q(fx, "INSERT INTO book (title_id, profile_id) SELECT %" G_GINT64_FORMAT ", min(id) FROM book_profile", id));
	return id;
}

static void
expect_cover(
	Fixture     *fx,
	gint64       title,
	const gchar *want
){
	g_autofree gchar *got = q(fx, "SELECT coalesce(poster_provider || ' ' || poster_ref, 'none') FROM meta_title"
		" WHERE id = %" G_GINT64_FORMAT, title);

	g_assert_cmpstr(got, ==, want);
}

/* One run of books.covers: "looked found failed". */
static void
run_covers(
	Fixture *fx,
	guint    looked,
	guint    found,
	guint    failed
){
	g_autoptr(GError) error = NULL;
	AxisBooksCoversReport report;

	g_assert_true(axis_books_covers_run(fx->books, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.looked, ==, looked);
	g_assert_cmpuint(report.found, ==, found);
	g_assert_cmpuint(report.failed, ==, failed);
}

/* How often Open Library was asked for @isbn. */
static guint
asked_for(
	Fixture     *fx,
	const gchar *isbn
){
	g_autofree gchar *path = g_strdup_printf("/isbn/%s.json", isbn);

	return axis_test_plex_count(fx->ol->api, path);
}

/* A person adds @title, again when it is managed. */
static void
add_by_hand(
	Fixture *fx,
	gint64   title
){
	g_autoptr(GError) error = NULL;
	AxisBooksAdd add;
	gint64 book = 0;

	g_free(q(fx, "DELETE FROM book WHERE title_id = %" G_GINT64_FORMAT, title));
	memset(&add, 0, sizeof(add));
	add.title_id = title;
	g_assert_true(axis_books_add(fx->books, &add, "root", &book, &error));
	g_assert_no_error(error);
}

static void
covers_ready(Fixture *fx)
{
	switch_on(fx);
	/* (The pace is test-meta-openlibrary.c's.) */
	g_assert_true(axis_meta_skip_waits(fx->meta, "openlibrary"));
}

/* Each way of an add: by hand the cover is asked for at once; a follow's
 * book and a request's are added without a question, and the job, which the
 * module schedules, brings their covers.  (An import folder's, a Calibre
 * library's and one found on disk: test-books-import-folder.c and
 * test-identify-books.c.) */
static void
test_covers_ways(Fixture *fx, gconstpointer data)
{
	const AxisModuleInfo *module = axis_books_get_module();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *follow = NULL;
	AxisBooksAdd add;
	AxisDbConn *conn;
	gboolean scheduled = FALSE;
	gint64 by_hand;
	gint64 followed;
	gint64 requested;
	gint64 book = 0;
	guint i;

	covers_ready(fx);
	axis_test_openlibrary_add_work(fx->ol, 1, "Tin Lighthouse", COVER_A, 9700001, 0);
	axis_test_openlibrary_add_work(fx->ol, 2, "Tin Harbour", COVER_B, 9700002, 0);
	axis_test_openlibrary_add_work(fx->ol, 3, "Tin Orchard", COVER_C, 9700003, 0);
	by_hand = coverless(fx, 1, "Tin Lighthouse", COVER_A);
	followed = coverless(fx, 2, "Tin Harbour", COVER_B);
	requested = coverless(fx, 3, "Tin Orchard", COVER_C);

	memset(&add, 0, sizeof(add));
	add.title_id = by_hand;
	g_assert_true(axis_books_add(fx->books, &add, "root", &book, &error));
	g_assert_no_error(error);
	/* (The answer may come after the add's wait on a busy machine.) */
	(void)axis_test_wait_query(fx->t->db, "SELECT count(*) FROM meta_title WHERE poster_provider = 'openlibrary'", "1",
		60000);
	expect_cover(fx, by_hand, "openlibrary /b/id/9700001");

	follow = q(fx, "WITH a AS (INSERT INTO meta_book_author (name) VALUES ('Ann Example') RETURNING id)"
		" INSERT INTO book_follow (kind, author_id, name, mode, profile_id) SELECT 'author', a.id, 'Ann Example', 'new',"
		" (SELECT min(id) FROM book_profile) FROM a RETURNING id");
	memset(&add, 0, sizeof(add));
	add.title_id = followed;
	add.follow_id = g_ascii_strtoll(follow, NULL, 10);
	add.stored_only = TRUE;
	g_assert_true(axis_books_add(fx->books, &add, NULL, &book, &error));
	g_assert_no_error(error);

	memset(&add, 0, sizeof(add));
	add.title_id = requested;
	add.by_request = TRUE;
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_books_add_on(fx->books, conn, &add, "root", &book, &error));
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);

	g_assert_cmpuint(asked_for(fx, COVER_B) + asked_for(fx, COVER_C), ==, 0);
	run_covers(fx, 2, 2, 0);
	expect_cover(fx, followed, "openlibrary /b/id/9700002");
	expect_cover(fx, requested, "openlibrary /b/id/9700003");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_cover_ask"), ==, 0);
	run_covers(fx, 0, 0, 0);

	for (i = 0; module->job_schedules[i].name != NULL; i++)
		scheduled = scheduled || g_strcmp0(module->job_schedules[i].kind, AXIS_BOOKS_COVERS_KIND) == 0;
	g_assert_true(scheduled);
	(void)data;
}

/* Whom the job leaves alone, with nothing asked, and its bound. */
static void
test_covers_bound(Fixture *fx, gconstpointer data)
{
	static const gchar *const isbns[] = { "9780000007049", "9780000007056", "9780000007063", "9780000007070",
		"9780000007087", "9780000007094", "9780000007100" };
	gint64 no_isbn;
	gint64 own_record;
	gint64 with_cover;
	guint i;

	covers_ready(fx);
	/* No ISBN. */
	no_isbn = coverless_book(fx, 1, "Paper Quay", "");
	/* Neither held nor wanted. */
	coverless(fx, 2, "Paper Mill", COVER_A);
	/* Its record is Open Library's, which has no cover of it. */
	own_record = coverless_book(fx, 3, "Paper Tide", COVER_B);
	g_free(q(fx, "UPDATE meta_title SET provider = 'openlibrary', provider_id = 'OL9700090W' WHERE id = %"
		G_GINT64_FORMAT, own_record));
	g_free(q(fx, "UPDATE meta_external_id SET scheme = 'openlibrary', value = 'OL9700090W' WHERE title_id = %"
		G_GINT64_FORMAT, own_record));
	/* A cover of its own. */
	with_cover = coverless_book(fx, 4, "Paper Bell", COVER_C);
	g_free(q(fx, "UPDATE meta_title SET poster_ref = '/editions/6100003/a.jpg' WHERE id = %" G_GINT64_FORMAT,
		with_cover));
	run_covers(fx, 0, 0, 0);
	/* Nor does a person's add ask for one of them. */
	add_by_hand(fx, with_cover);
	add_by_hand(fx, own_record);
	/* (One without an ISBN is not kept as asked for: it is once it has one.) */
	add_by_hand(fx, no_isbn);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_cover_ask"), ==, 0);
	/* A run that is cancelled asks for none. */
	{
		g_autoptr(GCancellable) cancelled = g_cancellable_new();
		g_autoptr(GError) error = NULL;
		AxisBooksCoversReport report;

		coverless_book(fx, 5, "Paper Gate", COVER_D);
		g_cancellable_cancel(cancelled);
		g_assert_true(axis_books_covers_run(fx->books, cancelled, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, 0);
		axis_test_db_exec(fx->t->db, "DELETE FROM book b USING meta_title t WHERE t.id = b.title_id"
			" AND t.title = 'Paper Gate'");
	}

	/* More books than a run looks for: the rest is the next run's. */
	G_STATIC_ASSERT(G_N_ELEMENTS(isbns) > AXIS_BOOKS_COVERS_PER_RUN);
	for (i = 0; i < G_N_ELEMENTS(isbns); i++) {
		g_autofree gchar *title = g_strdup_printf("Made-up Shelf %u", i + 1);

		axis_test_openlibrary_add_work(fx->ol, 10 + i, title, isbns[i], 9700010 + i, 0);
		coverless_book(fx, 10 + i, title, isbns[i]);
	}
	run_covers(fx, AXIS_BOOKS_COVERS_PER_RUN, AXIS_BOOKS_COVERS_PER_RUN, 0);
	run_covers(fx, G_N_ELEMENTS(isbns) - AXIS_BOOKS_COVERS_PER_RUN, G_N_ELEMENTS(isbns) - AXIS_BOOKS_COVERS_PER_RUN, 0);
	run_covers(fx, 0, 0, 0);
	g_assert_cmpuint(asked_for(fx, COVER_A) + asked_for(fx, COVER_B) + asked_for(fx, COVER_C), ==, 0);
	(void)data;
}

/* The ISBNs of a book: the next one when one gives no cover, three at most,
 * and none of them again before its time. */
static void
test_covers_isbns(Fixture *fx, gconstpointer data)
{
	gint64 title;

	covers_ready(fx);
	/* Unknown to Open Library, all four: three are asked for. */
	title = coverless_book(fx, 1, "Salt Almanac", COVER_A " " COVER_B " " COVER_C " " COVER_D);
	run_covers(fx, 1, 0, 0);
	expect_cover(fx, title, "none");
	g_assert_cmpuint(asked_for(fx, COVER_A), ==, 1);
	g_assert_cmpuint(asked_for(fx, COVER_B), ==, 1);
	g_assert_cmpuint(asked_for(fx, COVER_C), ==, 1);
	g_assert_cmpuint(asked_for(fx, COVER_D), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_cover_ask WHERE cardinality(asked) = 3 AND failures = 0"
		" AND next_at BETWEEN now() + interval '29 days' AND now() + interval '31 days'"), ==, 1);
	/* Not again, whatever the store of lookups still knows. */
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_search");
	run_covers(fx, 0, 0, 0);
	add_by_hand(fx, title);
	g_assert_cmpuint(asked_for(fx, COVER_A), ==, 1);
	/* Its time come: from the first again, which has a cover now. */
	axis_test_openlibrary_add_work(fx->ol, 1, "Salt Almanac", COVER_A, 9700001, 0);
	axis_test_db_exec(fx->t->db, "UPDATE book_cover_ask SET next_at = now() - interval '1 minute'");
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, title, "openlibrary /b/id/9700001");
	g_assert_cmpuint(asked_for(fx, COVER_A), ==, 2);
	g_assert_cmpuint(asked_for(fx, COVER_B), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_cover_ask"), ==, 0);
	(void)data;
}

/* An ISBN whose work is not the one the first ISBN gave: its cover is the
 * book's when it is a work of the same title, and not when it is another
 * book's.  The cover of an edition serves a work that has none. */
static void
test_covers_other_work(Fixture *fx, gconstpointer data)
{
	gint64 same;
	gint64 other;
	gint64 edition;
	gint64 twin;

	covers_ready(fx);
	axis_test_openlibrary_add_work(fx->ol, 1, "Glass Ferry", COVER_A, 0, 0);
	axis_test_openlibrary_add_work(fx->ol, 2, "Glass Ferry: A Novel", COVER_B, 9700002, 0);
	same = coverless_book(fx, 1, "Glass Ferry", COVER_A " " COVER_B " " COVER_C);
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, same, "openlibrary /b/id/9700002");
	/* Found by the second: the third was not asked for. */
	g_assert_cmpuint(asked_for(fx, COVER_C), ==, 0);

	axis_test_openlibrary_add_work(fx->ol, 3, "Brass Ferry", "9780000007049", 0, 0);
	axis_test_openlibrary_add_work(fx->ol, 4, "The Ferryman Omnibus", "9780000007056", 9700004, 0);
	other = coverless_book(fx, 2, "Brass Ferry", "9780000007049 9780000007056");
	run_covers(fx, 1, 0, 0);
	expect_cover(fx, other, "none");

	/* Nor is a cover that is not Open Library's: that ISBN's work is known
	 * already as another record of Hardcover's, with a cover of its own. */
	axis_test_openlibrary_add_work(fx->ol, 6, "Pewter Ferry", "9780000007070", 9700006, 0);
	twin = coverless(fx, 4, "Pewter Ferry", "");
	g_free(q(fx, "UPDATE meta_title SET poster_ref = '/editions/6100003/a.jpg' WHERE id = %" G_GINT64_FORMAT, twin));
	g_free(q(fx, "INSERT INTO meta_external_id (title_id, kind, scheme, value) VALUES (%" G_GINT64_FORMAT ", 'book',"
		" 'openlibrary', 'OL9700006W')", twin));
	other = coverless_book(fx, 5, "Pewter Ferry", "9780000007070");
	run_covers(fx, 1, 0, 0);
	expect_cover(fx, other, "none");

	/* A cover that came meanwhile stays. */
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_meta_lend_cover(fx->meta, twin, "openlibrary", "/b/id/9700006", &error));
		g_assert_no_error(error);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE poster_ref = '/editions/6100003/a.jpg'"),
			==, 1);
	}

	/* A work with a cover shows its own, not the edition's. */
	axis_test_openlibrary_add_work(fx->ol, 7, "Zinc Ferry", "9780000007087", 9700007, 9700008);
	other = coverless_book(fx, 6, "Zinc Ferry", "9780000007087");
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, other, "openlibrary /b/id/9700007");

	axis_test_openlibrary_add_work(fx->ol, 5, "Copper Ferry", "9780000007063", 0, 9700005);
	edition = coverless_book(fx, 3, "Copper Ferry", "9780000007063");
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, edition, "openlibrary /b/id/9700005");
	(void)data;
}

/* A provider that fails changes nothing and is not asked again at once; the
 * run ends there, and the round goes on later after the ISBN that was
 * answered. */
static void
test_covers_not_answered(Fixture *fx, gconstpointer data)
{
	const gchar *const wait[] = { "Retry-After", "600", NULL };
	gint64 first;
	gint64 second;
	guint requests;

	covers_ready(fx);
	axis_test_plex_route(fx->ol->api, "/isbn/" COVER_B ".json", -1, AXIS_TEST_PLEX_NORMAL, 500, "", 0);
	axis_test_openlibrary_add_work(fx->ol, 2, "Slate Harbour", COVER_C, 9700002, 0);
	first = coverless_book(fx, 1, "Slate Lighthouse", COVER_A " " COVER_B);
	second = coverless_book(fx, 2, "Slate Harbour", COVER_C);
	run_covers(fx, 1, 0, 1);
	expect_cover(fx, first, "none");
	expect_cover(fx, second, "none");
	g_assert_cmpuint(asked_for(fx, COVER_C), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_cover_ask WHERE asked = '{" COVER_A "}' AND failures = 1"
		" AND next_at BETWEEN now() + interval '50 minutes' AND now() + interval '61 minutes'"), ==, 1);

	/* The other book is asked for, and the first not yet. */
	requests = asked_for(fx, COVER_B);
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, second, "openlibrary /b/id/9700002");
	run_covers(fx, 0, 0, 0);
	g_assert_cmpuint(asked_for(fx, COVER_B), ==, requests);

	/* Failed again, asked to wait: twice as long. */
	axis_test_plex_route_full(fx->ol->api, "/isbn/" COVER_B ".json", 429, NULL, NULL, wait);
	axis_test_db_exec(fx->t->db, "UPDATE book_cover_ask SET next_at = now() - interval '1 minute'");
	run_covers(fx, 1, 0, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_cover_ask WHERE failures = 2 AND next_at BETWEEN now() +"
		" interval '110 minutes' AND now() + interval '121 minutes'"), ==, 1);
	/* While Open Library is to be left alone, no book is asked for, by the
	 * job or by an add, and none is counted as failed. */
	{
		gint64 third = coverless(fx, 3, "Slate Orchard", COVER_D);

		requests = axis_test_plex_n_requests(fx->ol->api);
		add_by_hand(fx, third);
		run_covers(fx, 0, 0, 0);
		g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, requests);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_cover_ask"), ==, 1);
		g_free(q(fx, "DELETE FROM book WHERE title_id = %" G_GINT64_FORMAT, third));
	}

	/* Answered: the cover, and the first ISBN was not asked for again. */
	g_assert_true(axis_meta_skip_waits(fx->meta, "openlibrary"));
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_search");
	axis_test_openlibrary_add_work(fx->ol, 1, "Slate Lighthouse", COVER_B, 9700001, 0);
	axis_test_db_exec(fx->t->db, "UPDATE book_cover_ask SET next_at = now() - interval '1 minute'");
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, first, "openlibrary /b/id/9700001");
	g_assert_cmpuint(asked_for(fx, COVER_A), ==, 1);
	(void)data;
}

/* An ISBN whose answer always fails is let go after five times, and the
 * book's next one is asked for. */
static void
test_covers_never_answered(Fixture *fx, gconstpointer data)
{
	gint64 title;
	guint i;

	covers_ready(fx);
	axis_test_plex_route(fx->ol->api, "/isbn/" COVER_A ".json", -1, AXIS_TEST_PLEX_NORMAL, 500, "", 0);
	axis_test_openlibrary_add_work(fx->ol, 1, "Chalk Harbour", COVER_B, 9700001, 0);
	title = coverless_book(fx, 1, "Chalk Harbour", COVER_A " " COVER_B);
	for (i = 0; i < AXIS_BOOKS_COVERS_TRIES; i++) {
		g_assert_cmpuint(asked_for(fx, COVER_B), ==, 0);
		run_covers(fx, 1, 0, 1);
		g_assert_true(axis_meta_skip_waits(fx->meta, "openlibrary"));
		axis_test_db_exec(fx->t->db, "UPDATE book_cover_ask SET next_at = now() - interval '1 minute'");
	}
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, title, "openlibrary /b/id/9700001");
	(void)data;
}

/* An answer that cannot be read (an edition of no work) is an answer: the
 * next ISBN is asked for. */
static void
test_covers_unreadable(Fixture *fx, gconstpointer data)
{
	static const gchar text[] = "{\"key\": \"/books/OL9700009M\", \"title\": \"Moss Harbour\"}";
	g_autoptr(GBytes) body = g_bytes_new_static(text, strlen(text));
	gint64 title;

	covers_ready(fx);
	axis_test_plex_route_full(fx->ol->api, "/isbn/" COVER_A ".json", 200, "application/json", body, NULL);
	axis_test_openlibrary_add_work(fx->ol, 1, "Moss Harbour", COVER_B, 9700001, 0);
	title = coverless_book(fx, 1, "Moss Harbour", COVER_A " " COVER_B);
	run_covers(fx, 1, 1, 0);
	expect_cover(fx, title, "openlibrary /b/id/9700001");
	(void)data;
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/books/state/dates-in-words", test_dates_in_words);
	g_test_add_func("/books/hardcover/client-id", test_client_id);
	AXIS_TEST_ADD_DB_CASE("/books/module/off-by-default", Fixture, NULL, test_off_by_default);
	AXIS_TEST_ADD_DB_CASE("/books/module/switched-off-keeps", Fixture, NULL, test_switched_off_keeps);
	AXIS_TEST_ADD_DB_CASE("/books/add/by-isbn", Fixture, NULL, test_by_isbn);
	AXIS_TEST_ADD_DB_CASE("/books/add/twice", Fixture, NULL, test_twice);
	AXIS_TEST_ADD_DB_CASE("/books/state/not-out-yet", Fixture, NULL, test_not_out_yet);
	AXIS_TEST_ADD_DB_CASE("/books/profile/epub-before-mobi", Fixture, NULL, test_epub_before_mobi);
	AXIS_TEST_ADD_DB_CASE("/books/profile/format-not-taken", Fixture, NULL, test_format_not_taken);
	AXIS_TEST_ADD_DB_CASE("/books/profile/pack", Fixture, NULL, test_pack);
	AXIS_TEST_ADD_DB_CASE("/books/match/same-author-other-book", Fixture, NULL, test_same_author_other_book);
	AXIS_TEST_ADD_DB_CASE("/books/match/other-author", Fixture, NULL, test_other_author);
	AXIS_TEST_ADD_DB_CASE("/books/match/article-at-the-end", Fixture, NULL, test_article_at_the_end);
	AXIS_TEST_ADD_DB_CASE("/books/match/two-works-one-title", Fixture, NULL, test_two_works_one_title);
	AXIS_TEST_ADD_DB_CASE("/books/schedule/pacing", Fixture, NULL, test_pacing);
	AXIS_TEST_ADD_DB_CASE("/books/schedule/twenty-searches", Fixture, NULL, test_twenty_searches);
	AXIS_TEST_ADD_DB_CASE("/books/state/nothing-acceptable", Fixture, NULL, test_nothing_acceptable);
	AXIS_TEST_ADD_DB_CASE("/books/import/right-book", Fixture, NULL, test_import_right_book);
	AXIS_TEST_ADD_DB_CASE("/books/import/another-book", Fixture, NULL, test_import_another_book);
	AXIS_TEST_ADD_DB_CASE("/books/import/drm", Fixture, NULL, test_import_drm);
	AXIS_TEST_ADD_DB_CASE("/books/import/fake-release", Fixture, "The Saltmere Ledger.pdf.exe", test_import_fake_release);
	AXIS_TEST_ADD_DB_CASE("/books/import/fake-release-prc", Fixture, "The Saltmere Ledger.prc.exe", test_import_fake_release);
	AXIS_TEST_ADD_DB_CASE("/books/import/program-marker", Fixture, NULL, test_import_program_marker);
	AXIS_TEST_ADD_DB_CASE("/books/import/fake-release-not-caught", Fixture, NULL, test_import_fake_release_not_caught);
	AXIS_TEST_ADD_DB_CASE("/books/import/hostile", Fixture, NULL, test_import_hostile);
	AXIS_TEST_ADD_DB_CASE("/books/import/filed", Fixture, NULL, test_import_filed);
	AXIS_TEST_ADD_DB_CASE("/books/import/folder-large-file", Fixture, NULL, test_import_folder_large_file);
	AXIS_TEST_ADD_DB_CASE("/books/import/folder-bare-file", Fixture, "bare", test_import_folder_large_file);
	AXIS_TEST_ADD_DB_CASE("/books/import/folder-archive-hardlink", Fixture, AXIS_IMPORT_TAKE_HARDLINK,
		test_import_folder_large_file);
	AXIS_TEST_ADD_DB_CASE("/books/import/folder-archive-move", Fixture, AXIS_IMPORT_TAKE_MOVE,
		test_import_folder_large_file);
	AXIS_TEST_ADD_DB_CASE("/books/import/name-taken", Fixture, NULL, test_import_name_taken);
	AXIS_TEST_ADD_DB_CASE("/books/schedule/mobi-not-searched", Fixture, NULL, test_mobi_not_searched);
	AXIS_TEST_ADD_DB_CASE("/books/import/prc-mobi", Fixture, "mobi", test_import_prc);
	AXIS_TEST_ADD_DB_CASE("/books/import/prc-other", Fixture, NULL, test_import_prc);
	AXIS_TEST_ADD_DB_CASE("/books/convert/after-import", Fixture, NULL, test_convert_after_import);
	AXIS_TEST_ADD_DB_CASE("/books/convert/locked-at-import", Fixture, NULL, test_convert_locked_import);
	AXIS_TEST_ADD_DB_CASE("/books/handover/original-not-converted", Fixture, NULL, test_handover_mobi_not_converted);
	AXIS_TEST_ADD_DB_CASE("/books/import/isbn-x", Fixture, NULL, test_import_isbn_x);
	AXIS_TEST_ADD_DB_CASE("/books/import/link-fails", Fixture, NULL, test_import_link_fails);
	AXIS_TEST_ADD_DB_CASE("/books/import/one-file", Fixture, NULL, test_import_one_file);
	AXIS_TEST_ADD_DB_CASE("/books/import/language", Fixture, NULL, test_import_language);
	AXIS_TEST_ADD_DB_CASE("/books/import/language-follows", Fixture, "region", test_import_language_follows);
	AXIS_TEST_ADD_DB_CASE("/books/import/relink-keeps", Fixture, NULL, test_import_relink_keeps);
	AXIS_TEST_ADD_DB_CASE("/books/import/stranded", Fixture, NULL, test_import_stranded);
	AXIS_TEST_ADD_DB_CASE("/books/handover/handed-over", Fixture, NULL, test_handover_handed_over);
	AXIS_TEST_ADD_DB_CASE("/books/handover/crash-before-rename", Fixture, NULL, test_handover_crash_before_rename);
	AXIS_TEST_ADD_DB_CASE("/books/handover/crash-after-rename", Fixture, NULL, test_handover_crash_after_rename);
	AXIS_TEST_ADD_DB_CASE("/books/handover/taken", Fixture, NULL, test_handover_taken);
	AXIS_TEST_ADD_DB_CASE("/books/handover/not-taken", Fixture, NULL, test_handover_not_taken);
	AXIS_TEST_ADD_DB_CASE("/books/handover/folder-problems", Fixture, NULL, test_handover_folder_problems);
	AXIS_TEST_ADD_DB_CASE("/books/handover/second", Fixture, NULL, test_handover_second);
	AXIS_TEST_ADD_DB_CASE("/books/handover/take-back-twice", Fixture, NULL, test_handover_take_back_twice);
	AXIS_TEST_ADD_DB_CASE("/books/handover/take-back-watched", Fixture, NULL, test_handover_take_back_watched);
	AXIS_TEST_ADD_DB_CASE("/books/handover/take-back-cut-short", Fixture, NULL, test_handover_take_back_cut_short);
	AXIS_TEST_ADD_DB_CASE("/books/handover/take-back-other-content", Fixture, NULL,
		test_handover_take_back_other_content);
	AXIS_TEST_ADD_DB_CASE("/books/handover/changed-copy", Fixture, NULL, test_handover_changed_copy);
	AXIS_TEST_ADD_DB_CASE("/books/handover/source-gone", Fixture, NULL, test_handover_source_gone);
	AXIS_TEST_ADD_DB_CASE("/books/handover/folder-removed", Fixture, NULL, test_handover_folder_removed);
	AXIS_TEST_ADD_DB_CASE("/books/handover/axis-folders", Fixture, NULL, test_handover_axis_folders);
	AXIS_TEST_ADD_DB_CASE("/books/handover/no-checksum", Fixture, NULL, test_handover_no_checksum);
	AXIS_TEST_ADD_DB_CASE("/books/handover/taken-at-once", Fixture, NULL, test_handover_taken_at_once);
	AXIS_TEST_ADD_DB_CASE("/books/handover/cannot-look", Fixture, NULL, test_handover_cannot_look);
	AXIS_TEST_ADD_DB_CASE("/books/handover/kind-changed", Fixture, NULL, test_handover_kind_changed);
	AXIS_TEST_ADD_DB_CASE("/books/handover/work-area", Fixture, NULL, test_handover_work_area);
	AXIS_TEST_ADD_DB_CASE("/books/duplicates/delete-keeps-a-file", Fixture, NULL, test_delete_keeps_a_file);
	AXIS_TEST_ADD_DB_CASE("/books/duplicates/delete-keeps-a-seen-file", Fixture, NULL, test_delete_keeps_a_seen_file);
	AXIS_TEST_ADD_DB_CASE("/books/import/names-windows-can-show", Fixture, NULL, test_names_windows_can_show);
	AXIS_TEST_ADD_DB_CASE("/books/import/names-keep-the-subtitle", Fixture, NULL, test_names_keep_the_subtitle);
	AXIS_TEST_ADD_DB_CASE("/books/covers/ways", Fixture, NULL, test_covers_ways);
	AXIS_TEST_ADD_DB_CASE("/books/covers/bound", Fixture, NULL, test_covers_bound);
	AXIS_TEST_ADD_DB_CASE("/books/covers/isbns", Fixture, NULL, test_covers_isbns);
	AXIS_TEST_ADD_DB_CASE("/books/covers/other-work", Fixture, NULL, test_covers_other_work);
	AXIS_TEST_ADD_DB_CASE("/books/covers/not-answered", Fixture, NULL, test_covers_not_answered);
	AXIS_TEST_ADD_DB_CASE("/books/covers/never-answered", Fixture, NULL, test_covers_never_answered);
	AXIS_TEST_ADD_DB_CASE("/books/covers/unreadable", Fixture, NULL, test_covers_unreadable);
	g_test_add_func("/books/handover/other-filesystem", test_handover_other_filesystem);
	return g_test_run();
}
