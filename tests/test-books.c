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
 * relink-keeps).  Open Library is a stand-in on loopback
 * (tests/axis-test-books.h), the indexer a Newznab stand-in that offers a
 * book search (tests/axis-test-newznab.h), the download client a fake
 * (tests/axis-test-download.h), and the downloaded book files are seeds of
 * the fuzz corpus (tests/fuzz/corpus/fuzz-book-*) or EPUBs the test makes
 * (epub_saying()), made-up books.
 */

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-newznab.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-newznab.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"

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
	g_assert_false(axis_book_state_from_name("handed_over", &state));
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
	AXIS_TEST_ADD_DB_CASE("/books/schedule/pacing", Fixture, NULL, test_pacing);
	AXIS_TEST_ADD_DB_CASE("/books/schedule/twenty-searches", Fixture, NULL, test_twenty_searches);
	AXIS_TEST_ADD_DB_CASE("/books/state/nothing-acceptable", Fixture, NULL, test_nothing_acceptable);
	AXIS_TEST_ADD_DB_CASE("/books/import/right-book", Fixture, NULL, test_import_right_book);
	AXIS_TEST_ADD_DB_CASE("/books/import/another-book", Fixture, NULL, test_import_another_book);
	AXIS_TEST_ADD_DB_CASE("/books/import/drm", Fixture, NULL, test_import_drm);
	AXIS_TEST_ADD_DB_CASE("/books/import/hostile", Fixture, NULL, test_import_hostile);
	AXIS_TEST_ADD_DB_CASE("/books/import/filed", Fixture, NULL, test_import_filed);
	AXIS_TEST_ADD_DB_CASE("/books/import/name-taken", Fixture, NULL, test_import_name_taken);
	AXIS_TEST_ADD_DB_CASE("/books/schedule/mobi-not-searched", Fixture, NULL, test_mobi_not_searched);
	AXIS_TEST_ADD_DB_CASE("/books/import/isbn-x", Fixture, NULL, test_import_isbn_x);
	AXIS_TEST_ADD_DB_CASE("/books/import/link-fails", Fixture, NULL, test_import_link_fails);
	AXIS_TEST_ADD_DB_CASE("/books/import/one-file", Fixture, NULL, test_import_one_file);
	AXIS_TEST_ADD_DB_CASE("/books/import/language", Fixture, NULL, test_import_language);
	AXIS_TEST_ADD_DB_CASE("/books/import/relink-keeps", Fixture, NULL, test_import_relink_keeps);
	return g_test_run();
}
