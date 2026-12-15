/*
 * test-books.c - the Books module with a real database: off until switched
 * on, adding a book by ISBN and twice, a book that is not out yet, and the
 * books kept while the module is off
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): A fresh installation; Switched off with books;
 * Added by ISBN; Twice; Not out yet.  Open Library is a stand-in on
 * loopback (tests/axis-test-books.h); nothing is downloaded, and no
 * indexer exists to be asked.
 */

#include <glib.h>
#include <string.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-library.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"

#define WAIT 5000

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
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, fx->t->storage);

	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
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
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_books_unref(fx->books);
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
	g_assert_false(axis_book_state_from_name("downloading", &state));
	g_assert_cmpstr(axis_book_state_label(AXIS_BOOK_NOT_MONITORED), ==, "Not monitored");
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
	return g_test_run();
}
