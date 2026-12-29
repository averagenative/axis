/*
 * test-books-import-folder.c - the import folder of Books with a real
 * database: files put into it, settled, checked, identified and filed, or
 * left where they are for a person
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, stage 3, tasks 5.20 to 5.36, 5.40 and 5.41 (the page's,
 * 5.37 to 5.39, are in test-web-books.c, and the kind's refusals, 5.42, in
 * test-storage.c), and the clean-up after filing, 5.80 to 5.90.  Open Library is a stand-in on loopback
 * (tests/axis-test-books.h): "The Saltmere Ledger" by Ann Example, "A Quiet
 * Orchard" by Bo Sample and Ann Example, and "Tidewater Almanac" by Cy
 * Placeholder, made-up books.  The files are EPUBs the test makes
 * (axis_test_books_epub()) and a MOBI seed of the fuzz corpus, padded past
 * 10 KiB.  The module's clock is moved ahead instead of waiting
 * (axis_books_import_folder_test_clock()), and a hook stops a run at a step
 * of a move, as if the daemon died there.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-epub.h"
#include "axis-test-library.h"
#include "axis-test-plugin.h"
#include "axis-test-storage.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "import/axis-import-watch.h"
#include "library/axis-library.h"
#include "library/axis-library-name.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-import-folder.h"
#include "modules/books/axis-books-private.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"
#include "storage/axis-volume-write.h"

AXIS_TEST_PLUGIN_MAIN;

#define CORPUS "tests/fuzz/corpus/"
#define INBOX  "inbox"
#define SHELF  "books"
#define FILED  "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub"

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
	gint64               inbox;
	gint64               shelf;
	gint64               offset;
	AxisBooksImportFolderReport report;
	GPtrArray           *paths;	/* freed at the end */
} Fixture;

static AxisModuleInfo meta_stand_in;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *inbox = NULL;
	AxisMetaTuning tuning;

	memset(fx, 0, sizeof(*fx));
	fx->paths = g_ptr_array_new_with_free_func(g_free);
	axis_test_log_init();
	axis_test_log_reset();
	axis_books_import_folder_test_clock(0);
	axis_books_import_folder_test_hook(NULL, NULL);
	axis_books_import_folder_test_budget(-1);
	axis_books_import_folder_test_claim_errno(0);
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
	/* (Not held to Open Library's request a second, which was most of the
	 * time of every test here: the pace is test-meta-openlibrary.c's.) */
	fx->ol->info.default_rate = 20;
	fx->ol->info.burst = 20;
	fx->ol->info.rate_without_contact = 0;
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->ol->info, &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, NULL, NULL, fx->t->storage);
	/* Writing allowed (the default is read-only). */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);

	/* A Books folder Axis keeps, and an import folder beside it. */
	fx->shelf = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, SHELF, AXIS_MEDIA_BOOKS);
	inbox = g_build_filename(fx->disk, INBOX, NULL);
	axis_test_storage_mkdir(inbox);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, INBOX, AXIS_MEDIA_BOOKS, "Book inbox",
		AXIS_ROOT_MODE_IMPORT, &fx->inbox, &error));
	g_assert_no_error(error);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_books_import_folder_test_clock(0);
	axis_books_import_folder_test_hook(NULL, NULL);
	axis_books_import_folder_test_budget(-1);
	axis_books_import_folder_test_claim_errno(0);
	axis_volume_write_test_fail_publish_sync(FALSE);
	axis_volume_write_test_fail_folder_sync(FALSE);
	axis_volume_write_test_fail_file_sync(FALSE);
	g_clear_pointer(&fx->paths, g_ptr_array_unref);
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

/* ── Helpers ────────────────────────────────────────────────────── */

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

static gint64
n(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

/* One run of the job. */
static void
run(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_books_import_folder_run(fx->books, NULL, &fx->report, &error));
	g_assert_no_error(error);
}

/* The module's clock @seconds further on. */
static void
later(
	Fixture *fx,
	gint64   seconds
){
	fx->offset += seconds * G_USEC_PER_SEC;
	axis_books_import_folder_test_clock(fx->offset);
}

/* A look, and another one past the settle time: a file that stayed as it
 * was is taken. */
static void
settle(Fixture *fx)
{
	run(fx);
	later(fx, 130);
	run(fx);
}

static gchar *
inbox_path(
	Fixture     *fx,
	const gchar *rel
){
	return g_build_filename(fx->disk, INBOX, rel, NULL);
}

static gchar *
shelf_path(
	Fixture     *fx,
	const gchar *rel
){
	return g_build_filename(fx->disk, SHELF, rel, NULL);
}

static void
put(
	const gchar  *path,
	const guint8 *bytes,
	gsize         length
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_path_get_dirname(path);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes, (gssize)length, &error));
	g_assert_no_error(error);
}

/* "settling", "waiting no_book", "done" of the latest item of @path. */
static gchar *
state_of(
	Fixture     *fx,
	const gchar *path
){
	return q(fx, "SELECT state || coalesce(' ' || reason, '') FROM book_import_item WHERE path = '%s'"
		" ORDER BY id DESC LIMIT 1", path);
}

static gint64
item_of(
	Fixture     *fx,
	const gchar *path
){
	g_autofree gchar *text = q(fx, "SELECT id FROM book_import_item WHERE path = '%s' ORDER BY id DESC LIMIT 1",
		path);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : 0;
}

/* What @path's latest item is, compared with @want. */
#define expect_state(fx, path, want) \
	G_STMT_START { \
		g_autofree gchar *expect_got = state_of((fx), (path)); \
		g_assert_cmpstr(expect_got, ==, (want)); \
	} G_STMT_END

/* A query's answer, compared with @want. */
#define expect_q(fx, want, ...) \
	G_STMT_START { \
		g_autofree gchar *expect_got = q((fx), __VA_ARGS__); \
		g_assert_cmpstr(expect_got, ==, (want)); \
	} G_STMT_END

/* A query's answer holds @part. */
#define expect_in(fx, part, ...) \
	G_STMT_START { \
		g_autofree gchar *expect_got = q((fx), __VA_ARGS__); \
		g_assert_nonnull(expect_got); \
		if (strstr(expect_got, (part)) == NULL) \
			g_error("\"%s\" is not in \"%s\"", (part), expect_got); \
	} G_STMT_END

static gboolean
exists(const gchar *path)
{
	struct stat st;

	return g_lstat(path, &st) == 0;
}

static guint
entries_of(const gchar *path)
{
	g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
	guint count = 0;

	if (dir == NULL)
		return 0;
	while (g_dir_read_name(dir) != NULL)
		count++;
	return count;
}

static gboolean
same_bytes(
	const gchar  *path,
	const guint8 *bytes,
	gsize         length
){
	g_autofree gchar *content = NULL;
	gsize got = 0;

	if (!g_file_get_contents(path, &content, &got, NULL))
		return FALSE;
	return got == length && memcmp(content, bytes, length) == 0;
}

/* The notices of the import folders now (the module's clock). */
static GPtrArray *
notices(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisAttentionReading reading;
	GPtrArray *items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_attention_item_free);

	memset(&reading, 0, sizeof(reading));
	reading.now_us = g_get_real_time() + fx->offset;
	reading.deadline_ms = 5000;
	g_assert_true(axis_books_import_folder_attention(fx->books, &reading, items, &error));
	g_assert_no_error(error);
	return items;
}

/* The import folder's settings as they are made, with Clean up after filing
 * off: nothing in the folder is moved but the books filed. */
static void
cleanup_off(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisBooksImportFolderSettings settings;

	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = fx->shelf;
	settings.add_books = TRUE;
	settings.cleanup = FALSE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
}

/* ── Book files ─────────────────────────────────────────────────── */

static GByteArray *
saltmere(gchar fill)
{
	return axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 12000, fill);
}

/* ── 5.20 to 5.36 ───────────────────────────────────────────────── */

/* 5.20: Filed from the import folder.  A file put into a folder of the
 * import folder waits until it stops changing, is checked, found (its
 * title and author), its book added (monitored, into the destination,
 * with "Ebook, any format") and moved into the book's place by one
 * rename; the folder it was in, empty then, is removed, and the import's
 * record, the book's file and its history say so. */
static void
test_filed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('a');
	g_autofree gchar *dropped = inbox_path(fx, "Ann Example/saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *folder = inbox_path(fx, "Ann Example");
	g_autofree gchar *top = g_build_filename(fx->disk, INBOX, NULL);
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *how = NULL;
	g_autofree gchar *came = NULL;
	g_autofree gchar *import = NULL;
	g_autofree gchar *events = NULL;
	g_autofree gchar *defaults = NULL;

	put(dropped, epub->data, epub->len);
	run(fx);
	{
		g_autofree gchar *state = state_of(fx, "Ann Example/saltmere.epub");

		g_assert_cmpstr(state, ==, "settling");
	}
	g_assert_true(exists(dropped));
	/* Its settings: the one Books folder Axis keeps, "Ebook, any format",
	 * books added. */
	defaults = q(fx, "SELECT f.dest_root_id = %" G_GINT64_FORMAT " AND p.name = 'Ebook, any format' AND f.add_books"
		" FROM book_import_folder f JOIN book_profile p ON p.id = f.profile_id", fx->shelf);
	g_assert_cmpstr(defaults, ==, "t");
	/* A minute on: not yet. */
	later(fx, 60);
	run(fx);
	g_assert_true(exists(dropped));
	later(fx, 70);
	run(fx);
	{
		g_autofree gchar *state = state_of(fx, "Ann Example/saltmere.epub");

		g_assert_cmpstr(state, ==, "done");
	}
	g_assert_cmpuint(fx->report.filed, ==, 1);
	g_assert_false(exists(dropped));
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	/* The folder it was in, empty now, is removed (Clean up after filing, on
	 * by default); the import folder stays. */
	g_assert_false(exists(folder));
	g_assert_true(g_file_test(top, G_FILE_TEST_IS_DIR));
	g_assert_cmpuint(fx->report.folders_removed, ==, 1);
	g_assert_cmpuint(entries_of(work), ==, 0);
	how = q(fx, "SELECT added_how || ' ' || monitored || ' ' || (root_id = %" G_GINT64_FORMAT ") || ' ' ||"
		" (SELECT name FROM book_profile WHERE id = profile_id) FROM book", fx->shelf);
	g_assert_cmpstr(how, ==, "import_folder true true Ebook, any format");
	came = q(fx, "SELECT f.came || ' ' || f.format || ' ' || lf.rel_path || ' ' || lf.state FROM book_file f"
		" JOIN library_file lf ON lf.id = f.file_id");
	g_assert_cmpstr(came, ==, "import_folder epub " FILED " present");
	import = q(fx, "SELECT module || ' ' || kind || ' ' || state || ' ' || mode || ' ' || source_path FROM import");
	g_assert_cmpstr(import, ==, "books manual imported move inbox/Ann Example/saltmere.epub");
	events = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM book_event");
	g_assert_cmpstr(events, ==, "added,imported");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'added' AND text LIKE"
		" 'Added by the import folder Book inbox, for the file Ann Example/saltmere.epub; monitored.'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_file WHERE kind = 'book' AND step = 'published'"
		" AND source_state = 'moved' AND library_file_id IS NOT NULL"), ==, 1);
	/* Nothing waits, and no notice. */
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 0);
	}
	/* The scanner never reads the import folder. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file WHERE root_id = (SELECT id FROM library_root"
		" WHERE mode = 'import')"), ==, 0);
}

/* 5.21: Still being copied.  A file that grows between looks is not taken
 * until two looks past the settle time see it the same. */
static void
test_still_being_copied(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('b');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	guint step;

	/* Written a third at a time, three minutes apart. */
	for (step = 1; step <= 3; step++) {
		put(dropped, epub->data, epub->len * step / 3);
		run(fx);
		g_assert_true(exists(dropped));
		g_assert_false(exists(filed));
		later(fx, 180);
	}
	{
		g_autofree gchar *state = state_of(fx, "saltmere.epub");

		g_assert_cmpstr(state, ==, "settling");
	}
	/* Whole and unchanged for three minutes now. */
	run(fx);
	g_assert_false(exists(dropped));
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	/* Nothing of a part was read: one item, one book, one file. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);
}

/* 5.22: A file copied in with its modification time in the past waits for
 * its change time: the time stamp a copy keeps says nothing. */
static void
test_change_time(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('c');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	struct timespec times[2];
	gint64 now = g_get_real_time();

	/* The rule itself: two looks two minutes apart are not enough while the
	 * change time is newer. */
	g_assert_false(axis_import_watch_settled(now - 600 * G_USEC_PER_SEC, 5, (now - 30 * G_USEC_PER_SEC) * 1000, now,
		120 * G_USEC_PER_SEC));
	g_assert_true(axis_import_watch_settled(now - 600 * G_USEC_PER_SEC, 5, (now - 180 * G_USEC_PER_SEC) * 1000, now,
		120 * G_USEC_PER_SEC));
	g_assert_false(axis_import_watch_settled(now - 600 * G_USEC_PER_SEC, 1, (now - 900 * G_USEC_PER_SEC) * 1000, now,
		120 * G_USEC_PER_SEC));

	put(dropped, epub->data, epub->len);
	/* A year ago, as `cp -p` keeps it. */
	times[0].tv_sec = time(NULL) - 365 * 86400;
	times[0].tv_nsec = 0;
	times[1] = times[0];
	g_assert_cmpint(utimensat(AT_FDCWD, dropped, times, 0), ==, 0);
	run(fx);
	later(fx, 60);
	run(fx);
	g_assert_true(exists(dropped));
	{
		g_autofree gchar *state = state_of(fx, "saltmere.epub");

		g_assert_cmpstr(state, ==, "settling");
	}
	later(fx, 65);
	run(fx);
	g_assert_false(exists(dropped));
}

/* 5.23: A file that another process holds open for writing is not taken
 * where a lease can be asked for. */
static void
test_write_lease(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('d');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *probe = inbox_path(fx, "probe.bin");
	gint writer;
	gint fd;

	/* Leases at all, here? */
	put(probe, (const guint8 *)"x", 1);
	fd = open(probe, O_RDONLY);
	g_assert_cmpint(fd, >=, 0);
	if (axis_import_watch_lease(fd) != AXIS_IMPORT_WATCH_LEASE_FREE) {
		close(fd);
		g_test_skip("the kernel gives no read lease on this file system");
		return;
	}
	close(fd);
	g_assert_cmpint(g_unlink(probe), ==, 0);

	put(dropped, epub->data, epub->len);
	writer = open(dropped, O_WRONLY);
	g_assert_cmpint(writer, >=, 0);
	settle(fx);
	g_assert_true(exists(dropped));
	{
		g_autofree gchar *state = state_of(fx, "saltmere.epub");

		g_assert_cmpstr(state, ==, "settling");
	}
	expect_q(fx, "t", "SELECT lease_ok FROM book_import_folder");
	/* The writer closes it: two looks later, it is taken. */
	close(writer);
	later(fx, 130);
	run(fx);
	g_assert_false(exists(dropped));
}

/* 5.24: A leading dot and each ending of a file being written are passed
 * by and not listed. */
static void
test_names_passed_by(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { ".saltmere.epub", "saltmere.epub.part", "saltmere.epub~",
		"saltmere.partial", "saltmere.epub.crdownload", "saltmere.epub.download", "saltmere.epub.tmp",
		"saltmere.temp", "SALTMERE.EPUB.PART", ".hidden/saltmere.epub", "Saltmere.epub.TMP" };
	g_autoptr(GByteArray) epub = saltmere('e');
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *path = inbox_path(fx, names[i]);

		put(path, epub->data, epub->len);
		g_assert_true(axis_import_watch_name_passed_by(strrchr(names[i], '/') != NULL ? strrchr(names[i], '/') + 1 :
			names[i]) || names[i][0] == '.');
	}
	g_assert_false(axis_import_watch_name_passed_by("saltmere.epub"));
	g_assert_false(axis_import_watch_name_passed_by("tmp.epub"));
	settle(fx);
	later(fx, 130);
	run(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *path = inbox_path(fx, names[i]);

		g_assert_true(exists(path));
	}
}

static gboolean
touch_on_read(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	if (strcmp(stage, "read") == 0)
		g_assert_cmpint(utimensat(AT_FDCWD, data, NULL, 0), ==, 0);
	return TRUE;
}

/* 5.25: A file whose values change during its read settles again, and
 * nothing of the read is recorded. */
static void
test_changed_after_read(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('f');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *kept = NULL;

	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(touch_on_read, dropped);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(exists(dropped));
	kept = q(fx, "SELECT state || ' ' || coalesce(sha256, '-') || ' ' || coalesce(said_title, '-') || ' ' ||"
		" looks_still FROM book_import_item");
	g_assert_cmpstr(kept, ==, "settling - - 1");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	/* Left alone, it is taken. */
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	g_assert_false(exists(dropped));
}

/* 5.26: A file cut short that grows again settles again; one that stays as
 * it is is refused as broken. */
static void
test_cut_short(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) whole = saltmere('g');
	g_autoptr(GByteArray) other = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 20000, 'h');
	g_autofree gchar *growing = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *stuck = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *cut = NULL;

	put(growing, whole->data, whole->len - 100);
	put(stuck, other->data, other->len - 100);
	settle(fx);
	cut = q(fx, "SELECT string_agg(state || ' ' || (cut_at IS NOT NULL), ',' ORDER BY path) FROM book_import_item");
	g_assert_cmpstr(cut, ==, "settling true,settling true");
	/* Within the settle time of the cut: nothing is concluded. */
	later(fx, 60);
	run(fx);
	{
		g_autofree gchar *still = state_of(fx, "tidewater.epub");

		g_assert_cmpstr(still, ==, "settling");
	}
	/* The first grows to its end. */
	put(growing, whole->data, whole->len);
	later(fx, 70);
	run(fx);
	{
		g_autofree gchar *broken = state_of(fx, "tidewater.epub");
		g_autofree gchar *again = state_of(fx, "saltmere.epub");

		g_assert_cmpstr(broken, ==, "refused broken");
		g_assert_cmpstr(again, ==, "settling");
	}
	g_assert_true(exists(stuck));
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	g_assert_false(exists(growing));
	g_assert_true(exists(stuck));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);
}

/* 5.27: A MOBI is filed as it is, and its EPUB copy is queued. */
static void
test_mobi(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *seed = NULL;
	g_autofree gchar *dropped = inbox_path(fx, "Saltmere.mobi");
	g_autofree gchar *filed = shelf_path(fx, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.mobi");
	g_autoptr(GByteArray) mobi = g_byte_array_new();
	gsize length = 0;

	g_assert_true(g_file_get_contents(CORPUS "fuzz-book-mobi/ok-saltmere", &seed, &length, &error));
	g_byte_array_append(mobi, (const guint8 *)seed, length);
	/* Past 10 KiB: the last record goes on. */
	while (mobi->len < 12 * 1024)
		g_byte_array_append(mobi, (const guint8 *)"\0\0\0\0\0\0\0\0", 8);
	put(dropped, mobi->data, mobi->len);
	settle(fx);
	g_assert_false(exists(dropped));
	g_assert_true(same_bytes(filed, mobi->data, mobi->len));
	expect_q(fx, "mobi import_folder", "SELECT format || ' ' || came FROM book_file");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion"), ==, 1);
}

/* 5.28: With Clean up after filing off, a second file of a book is left
 * where it is, and listed as its book's duplicate: of two files of one book
 * of the same format the first by name is filed. */
static void
test_second_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) first = saltmere('i');
	g_autoptr(GByteArray) second = saltmere('j');
	g_autofree gchar *a = inbox_path(fx, "a/saltmere.epub");
	g_autofree gchar *a_dir = inbox_path(fx, "a");
	g_autofree gchar *b = inbox_path(fx, "b/saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *text = NULL;
	g_autoptr(GPtrArray) items = NULL;
	gint64 id;

	cleanup_off(fx);
	put(a, first->data, first->len);
	put(b, second->data, second->len);
	settle(fx);
	g_assert_false(exists(a));
	g_assert_true(same_bytes(b, second->data, second->len));
	g_assert_true(same_bytes(filed, first->data, first->len));
	{
		g_autofree gchar *state = state_of(fx, "b/saltmere.epub");

		g_assert_cmpstr(state, ==, "duplicate has_file");
	}
	text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = 'b/saltmere.epub'");
	g_assert_nonnull(strstr(text, "This book already has a file ("));
	g_assert_nonnull(strstr(text, ": " FILED "), and Axis gives a book one file and never replaces it by itself."));
	g_assert_nonnull(strstr(text, "The file stays here, since Clean up after filing is off for this folder: delete "
		"it, dismiss it, or select Force import to file it in place of the book's file."));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 1);
	/* A notice that names the file and links to its row. */
	id = item_of(fx, "b/saltmere.epub");
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 1);
	{
		const AxisAttentionItem *item = g_ptr_array_index(items, 0);
		g_autofree gchar *href = g_strdup_printf("/books/import-folder#item-%" G_GINT64_FORMAT, id);

		g_assert_cmpstr(item->kind, ==, "books.import_folder");
		g_assert_cmpstr(item->name, ==, "b/saltmere.epub");
		g_assert_cmpstr(item->href, ==, href);
		g_assert_cmpint(item->severity, ==, AXIS_ATTENTION_WAITING);
	}
	/* Again later: still left, never replacing the book's file, and nothing
	 * in the recycle folder. */
	later(fx, 600);
	run(fx);
	g_assert_true(exists(b));
	g_assert_true(same_bytes(filed, first->data, first->len));
	g_assert_true(g_file_test(a_dir, G_FILE_TEST_IS_DIR));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
}

/* 5.29: Locked or broken: refused with the reason, and left. */
static void
test_locked_or_broken(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) locked = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, "META-INF/rights.xml", 12000,
		'k');
	g_autofree gchar *lock_path = inbox_path(fx, "locked.epub");
	g_autofree gchar *junk_path = inbox_path(fx, "junk.epub");
	g_autofree gchar *small_path = inbox_path(fx, "small.epub");
	g_autofree gchar *pdf_path = inbox_path(fx, "notes.azw");
	g_autofree gchar *junk = g_malloc0(12000);
	g_autofree gchar *reasons = NULL;
	g_autofree gchar *lock_text = NULL;
	g_autoptr(GPtrArray) items = NULL;

	memset(junk, 'z', 12000);
	put(lock_path, locked->data, locked->len);
	put(junk_path, (const guint8 *)junk, 12000);
	put(small_path, (const guint8 *)junk, 2000);
	put(pdf_path, (const guint8 *)junk, 12000);
	settle(fx);
	reasons = q(fx, "SELECT string_agg(path || ' ' || state || ' ' || reason, ',' ORDER BY path)"
		" FROM book_import_item");
	g_assert_cmpstr(reasons, ==, "junk.epub refused not_format,locked.epub refused locked,notes.azw refused "
		"format_not_taken,small.epub refused too_small");
	lock_text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = 'locked.epub'");
	g_assert_nonnull(strstr(lock_text, "The file is locked by DRM ("));
	g_assert_nonnull(strstr(lock_text, "Axis does not remove DRM"));
	g_assert_true(exists(lock_path));
	g_assert_true(exists(junk_path));
	g_assert_true(exists(small_path));
	g_assert_true(exists(pdf_path));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	/* Four new files of one look: one notice of them, naming the first
	 * three and linking to the rows that wait (review, item 12). */
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 1);
	{
		const AxisAttentionItem *item = g_ptr_array_index(items, 0);

		g_assert_cmpstr(item->kind, ==, "books.import_folder_group");
		g_assert_cmpuint(item->count, ==, 4);
		g_assert_cmpstr(item->name, ==, "junk.epub, locked.epub, notes.azw");
		g_assert_nonnull(strstr(item->text, "4 files that Axis found together in the import folder Book inbox wait for "
			"you, the first of them"));
		g_assert_cmpstr(item->tail, ==, ", and more. See why on the page.");
		g_assert_cmpstr(item->href, ==, "/books/import-folder#waiting");
	}
}

/* 5.30: With Clean up after filing off, folders stay: the folders a file
 * was in, emptied, and an empty folder are left as they are, a day on too,
 * and nothing else in the folder changes. */
static void
test_folders_stay(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('l');
	g_autofree gchar *dropped = inbox_path(fx, "Deep/Er/saltmere.epub");
	g_autofree gchar *deep = inbox_path(fx, "Deep/Er");
	g_autofree gchar *empty = inbox_path(fx, "Empty");
	g_autofree gchar *cover = inbox_path(fx, "Deep/cover.jpg");
	g_autofree gchar *opf = inbox_path(fx, "Deep/metadata.opf");

	cleanup_off(fx);
	put(dropped, epub->data, epub->len);
	g_assert_cmpint(g_mkdir(empty, 0755), ==, 0);
	put(cover, (const guint8 *)"not really a jpeg", 17);
	put(opf, (const guint8 *)"<package/>", 10);
	settle(fx);
	g_assert_false(exists(dropped));
	g_assert_true(g_file_test(deep, G_FILE_TEST_IS_DIR));
	g_assert_cmpuint(entries_of(deep), ==, 0);
	g_assert_true(g_file_test(empty, G_FILE_TEST_IS_DIR));
	g_assert_true(same_bytes(cover, (const guint8 *)"not really a jpeg", 17));
	g_assert_true(same_bytes(opf, (const guint8 *)"<package/>", 10));
	/* The other files are counted, not listed. */
	g_assert_cmpint(n(fx, "SELECT others FROM book_import_folder"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item"), ==, 1);
	later(fx, 2 * 86400);
	run(fx);
	g_assert_true(g_file_test(deep, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(empty, G_FILE_TEST_IS_DIR));
	g_assert_true(same_bytes(cover, (const guint8 *)"not really a jpeg", 17));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
}

typedef struct
{
	Fixture     *fx;
	const gchar *stage;
	gchar       *path;
	GByteArray  *with;
	gboolean     done;
} Change;

/* At @stage, once: the file at its name replaced by another (a new
 * inode), or the claimed file's bytes changed in place. */
static gboolean
change_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Change *c = data;

	if (c->done || strcmp(stage, c->stage) != 0)
		return TRUE;
	c->done = TRUE;
	if (strcmp(stage, "claim") == 0) {
		g_autofree gchar *temp = g_strdup_printf("%s.new", c->path);

		put(temp, c->with->data, c->with->len);
		g_assert_cmpint(g_rename(temp, c->path), ==, 0);
	} else {
		g_autofree gchar *claim = q(c->fx, "SELECT claim_name FROM book_import_item WHERE id = %" G_GINT64_FORMAT,
			item_id);
		g_autofree gchar *path = g_build_filename(c->fx->disk, ".axis-work", claim, NULL);
		gint fd = open(path, O_WRONLY);

		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(pwrite(fd, "Z", 1, 3000), ==, 1);
		close(fd);
	}
	return TRUE;
}

/* 5.31: Replaced during the move: a file replaced at its name before the
 * claim is not claimed; a claimed file whose bytes changed is named back
 * and waits; nothing is filed, and nothing is left in the work area. */
static void
test_replaced_during_move(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('m');
	g_autoptr(GByteArray) other = saltmere('n');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *filed = shelf_path(fx, FILED);
	Change change;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*was not claimed*");
	put(dropped, epub->data, epub->len);
	memset(&change, 0, sizeof(change));
	change.fx = fx;
	change.stage = "claim";
	change.path = dropped;
	change.with = other;
	axis_books_import_folder_test_hook(change_at, &change);
	settle(fx);
	g_assert_true(change.done);
	g_assert_true(same_bytes(dropped, other->data, other->len));
	g_assert_false(exists(filed));
	{
		g_autofree gchar *state = state_of(fx, "saltmere.epub");

		g_assert_cmpstr(state, ==, "settling");
	}
	g_assert_cmpuint(entries_of(work), ==, 0);

	/* Now the claimed file changes before it is compared. */
	memset(&change, 0, sizeof(change));
	change.fx = fx;
	change.stage = "claimed";
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(change.done);
	{
		g_autofree gchar *state = state_of(fx, "saltmere.epub");
		g_autofree gchar *text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = 'saltmere.epub'");

		g_assert_cmpstr(state, ==, "waiting changed");
		g_assert_nonnull(strstr(text, "The file changed while Axis moved it"));
	}
	g_assert_true(exists(dropped));
	g_assert_false(same_bytes(dropped, other->data, other->len));
	g_assert_false(exists(filed));
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	/* Its next look sees the change: it settles again. */
	run(fx);
	{
		g_autofree gchar *state = state_of(fx, "saltmere.epub");

		g_assert_cmpstr(state, ==, "settling");
	}
}

/* 5.32: A symbolic link to a book outside the folder is not followed, read
 * or moved. */
static void
test_links_not_followed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('o');
	g_autofree gchar *outside = g_build_filename(fx->t->dir, "outside.epub", NULL);
	g_autofree gchar *link = inbox_path(fx, "linked.epub");
	g_autofree gchar *folder_link = inbox_path(fx, "elsewhere");
	g_autofree gchar *elsewhere = g_build_filename(fx->t->dir, "elsewhere", NULL);
	g_autofree gchar *inside_elsewhere = g_build_filename(elsewhere, "saltmere.epub", NULL);
	g_autoptr(GPtrArray) items = NULL;

	put(outside, epub->data, epub->len);
	put(inside_elsewhere, epub->data, epub->len);
	g_assert_cmpint(symlink(outside, link), ==, 0);
	g_assert_cmpint(symlink(elsewhere, folder_link), ==, 0);
	settle(fx);
	later(fx, 130);
	run(fx);
	expect_q(fx, "elsewhere link refused link,linked.epub link refused link", "SELECT string_agg(path || ' ' ||"
		" kind || ' ' || state || ' ' || reason, ',' ORDER BY path)"
		" FROM book_import_item");
	g_assert_true(same_bytes(outside, epub->data, epub->len));
	g_assert_true(same_bytes(inside_elsewhere, epub->data, epub->len));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE sha256 IS NOT NULL"), ==, 0);
	/* Passed by: no notice. */
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 0);
}

/* 5.33: A ZIP and a RAR are listed as archives and left; an EPUB is not
 * taken for one. */
static void
test_archive_left(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('p');
	g_autofree gchar *zip = inbox_path(fx, "books.zip");
	g_autofree gchar *rar = inbox_path(fx, "more books.rar");
	g_autofree gchar *book = inbox_path(fx, "saltmere.epub");
	g_autoptr(GPtrArray) items = NULL;

	/* (An EPUB is a ZIP: the ZIP is one too.) */
	put(zip, epub->data, epub->len);
	put(rar, (const guint8 *)"Rar!\x1a\x07\x00", 7);
	put(book, epub->data, epub->len);
	settle(fx);
	expect_q(fx, "books.zip archive refused archive,more books.rar archive refused archive,saltmere.epub book done",
		"SELECT string_agg(path || ' ' || kind || ' ' || state || coalesce(' ' || reason, ''), ',' ORDER BY path)"
		" FROM book_import_item");
	g_assert_true(exists(zip));
	g_assert_true(exists(rar));
	expect_in(fx, "Unpack it here, and Axis takes the books in it.", "SELECT reason_text FROM book_import_item"
		" WHERE path = 'books.zip'");
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 0);
}

static gboolean
stop_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	return strcmp(stage, data) != 0;
}

/* 5.34: A destination on another disk gets a verified copy before the file
 * is removed; a copy that differs removes nothing in the import folder.
 * (The second disk is a folder of the same scratch file system, recorded
 * as a disk of its own: a move between them is a copy, as between two.) */
static void
test_other_disk(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('q');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'r');
	g_autofree gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'R');
	g_autofree gchar *second = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *third = inbox_path(fx, "orchard.epub");
	g_autofree gchar *filed = g_build_filename(disk2, "shelf", FILED, NULL);
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *tide_dir = g_build_filename(disk2, "shelf", "Cy Placeholder", "Tidewater Almanac", NULL);
	AxisBooksImportFolderSettings settings;
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 shelf2 = axis_test_library_add_root(fx->t, volume2, disk2, "shelf", AXIS_MEDIA_BOOKS);
	Change change;

	run(fx);
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = shelf2;
	settings.add_books = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);

	put(dropped, epub->data, epub->len);
	settle(fx);
	g_assert_false(exists(dropped));
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	g_assert_cmpuint(entries_of(work), ==, 0);
	expect_q(fx, "move_copy", "SELECT mode FROM import");
	expect_q(fx, "t", "SELECT claim_name IS NULL FROM book_import_item");

	/* A copy that differs: removed, and the file named back. */
	put(second, tide->data, tide->len);
	memset(&change, 0, sizeof(change));
	change.fx = fx;
	change.stage = "copy";
	axis_books_import_folder_test_hook(change_at, &change);
	run(fx);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(change.done);
	{
		g_autofree gchar *state = state_of(fx, "tidewater.epub");

		g_assert_cmpstr(state, ==, "waiting copy_differs");
	}
	g_assert_true(exists(second));
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_cmpuint(entries_of(tide_dir), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);

	/* Stopped once recorded, before the claimed file was removed: the end
	 * of the run removes it, after a last comparison. */
	axis_books_import_folder_test_hook(stop_at, "recorded");
	run(fx);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "tidewater.epub", "done");
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_false(exists(second));
	expect_q(fx, "t", "SELECT claim_name IS NULL FROM book_import_item WHERE path = 'tidewater.epub'"
		" AND state = 'done'");

	/* Stopped before the copy: the move goes on from the claimed file. */
	put(third, orchard->data, orchard->len);
	axis_books_import_folder_test_hook(stop_at, "copy");
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "orchard.epub", "placing");
	run(fx);
	expect_state(fx, "orchard.epub", "done");
	g_assert_false(exists(third));
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 3);
}

static void
unavailable(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	answer->status = 503;
	answer->content_type = g_strdup("text/plain");
	answer->body = g_bytes_new_static("down", 4);
}

/* An answer of another shape than Axis reads. */
static void
other_shape(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new_static("{\"docs\": 7}", 11);
}

/* add-books-module, task 15.16.  A provider that answers in a shape Axis
 * does not read leaves the file identifying, tried again on the same
 * back-off as one that does not answer, and its reason says that the
 * answer about the file could not be read, and why. */
static void
test_provider_unreadable(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 's');
	g_autofree gchar *dropped = inbox_path(fx, "tidewater.epub");
	guint asked;

	axis_test_plex_clear_routes(fx->ol->api);
	axis_test_plex_set_handler(fx->ol->api, other_shape, NULL);
	put(dropped, epub->data, epub->len);
	settle(fx);
	expect_q(fx, "identifying provider 1 true", "SELECT state || ' ' || reason || ' ' || tries || ' ' ||"
		" (next_try_at IS NOT NULL)"
		" FROM book_import_item");
	expect_q(fx, "Open Library's answer about this file could not be read: it has no list of results; Axis tries "
		"again later.", "SELECT reason_text FROM book_import_item");
	g_assert_true(exists(dropped));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	/* Not asked again before its time; then asked again. */
	asked = axis_test_plex_n_requests(fx->ol->api);
	run(fx);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, asked);
	later(fx, 310);
	run(fx);
	expect_q(fx, "identifying 2", "SELECT state || ' ' || tries FROM book_import_item");
	/* An answer that does not come: the reason says so. */
	axis_test_plex_set_handler(fx->ol->api, unavailable, NULL);
	later(fx, 910);
	run(fx);
	expect_q(fx, "identifying 3 Open Library did not answer; Axis tries again later.", "SELECT state || ' ' || tries"
		" || ' ' || reason_text FROM book_import_item");
}

/* 5.35: A provider that cannot be reached leaves the file identifying,
 * tried again, never matched by a guess, with no notice until a day. */
static void
test_provider_down(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 's');
	g_autofree gchar *dropped = inbox_path(fx, "tidewater.epub");
	guint asked;

	axis_test_plex_clear_routes(fx->ol->api);
	axis_test_plex_set_handler(fx->ol->api, unavailable, NULL);
	put(dropped, epub->data, epub->len);
	settle(fx);
	expect_q(fx, "identifying provider 1 true", "SELECT state || ' ' || reason || ' ' || tries || ' ' ||"
		" (next_try_at IS NOT NULL)"
		" FROM book_import_item");
	g_assert_true(exists(dropped));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 0);
	}
	/* Not asked again before its time. */
	asked = axis_test_plex_n_requests(fx->ol->api);
	run(fx);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, asked);
	/* Its time: asked again. */
	later(fx, 310);
	run(fx);
	expect_q(fx, "identifying 2", "SELECT state || ' ' || tries FROM book_import_item");
	/* A day on: a notice. */
	later(fx, 86400);
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 1);
		g_assert_nonnull(strstr(((AxisAttentionItem *)g_ptr_array_index(items, 0))->tail, "has not answered for a "
			"day"));
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	g_assert_true(exists(dropped));
}

/* 5.36: With "Add books that Books does not have yet" off, a file of an
 * unknown book waits, its book offered; one of a book of Books is filed. */
static void
test_add_books_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 't');
	g_autofree gchar *dropped = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *candidates = NULL;
	AxisBooksImportFolderSettings settings;

	run(fx);
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = fx->shelf;
	settings.add_books = FALSE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
	put(dropped, epub->data, epub->len);
	settle(fx);
	{
		g_autofree gchar *state = state_of(fx, "tidewater.epub");

		g_assert_cmpstr(state, ==, "waiting not_added");
	}
	candidates = q(fx, "SELECT candidates->0->>'l' FROM book_import_item");
	g_assert_cmpstr(candidates, ==, "Tidewater Almanac by Cy Placeholder");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	g_assert_true(exists(dropped));
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 1);
	}
	/* Chosen by a person: added, and filed. */
	g_assert_true(axis_books_import_item_choose(fx->books, item_of(fx, "tidewater.epub"),
		n(fx, "SELECT (candidates->0->>'t') FROM book_import_item"), "root", &error));
	g_assert_no_error(error);
	run(fx);
	g_assert_false(exists(dropped));
	expect_q(fx, "import_folder root", "SELECT added_how || ' ' || added_by FROM book");
}

/* With Read-only storage on, a file is checked and identified and waits;
 * the folder's card says why nothing moves, and it is filed once storage
 * is writable again. */
static void
test_read_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('r');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	put(dropped, epub->data, epub->len);
	settle(fx);
	expect_state(fx, "saltmere.epub", "identifying");
	expect_q(fx, "t", "SELECT book_id IS NOT NULL FROM book_import_item");
	g_assert_true(exists(dropped));
	g_assert_false(exists(filed));
	expect_in(fx, "Axis checks and identifies the files here, but moves none of them now: ",
		"SELECT look_problem FROM book_import_folder");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "saltmere.epub", "done");
	g_assert_false(exists(dropped));
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_q(fx, "t", "SELECT look_problem IS NULL FROM book_import_folder");
}

/* ── 5.40 and 5.41 ──────────────────────────────────────────────── */

/* One file of a book, stopped at @stage, and the run after a restart:
 * filed once, nothing left in the work area. */
static void
restart_at(
	Fixture     *fx,
	const gchar *stage,
	GByteArray  *epub,
	const gchar *rel
){
	g_autofree gchar *dropped = inbox_path(fx, rel);
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *state = NULL;
	gint64 files = n(fx, "SELECT count(*) FROM book_file");

	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(stop_at, (gpointer)stage);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	state = state_of(fx, rel);
	if (g_strcmp0(state, "placing") != 0)
		g_error("stopped at %s: %s, not placing", stage, state);
	g_free(state);
	run(fx);
	state = state_of(fx, rel);
	if (g_strcmp0(state, "done") != 0)
		g_error("after a stop at %s: %s", stage, state);
	placed = q(fx, "SELECT dest_dir || '/' || dest_name FROM book_import_item WHERE path = '%s' AND state = 'done'",
		rel);
	filed = shelf_path(fx, placed);
	g_assert_false(exists(dropped));
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, files + 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.state = 'present'"), ==, files + 1);
}

/* 5.40: A restart after the claim, and in each state of the table; a book
 * never added twice. */
static void
test_restart_in_each_state(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) saltmere_epub = saltmere('u');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'v');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'w');
	g_autoptr(GByteArray) tide_again = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'x');
	g_autofree gchar *tide_path = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *salt_path = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *lost_text = NULL;
	g_autofree gchar *removed_text = NULL;
	gint64 tide_title;
	gint64 book;

	/* identifying, its book added by this item and known: the book is not
	 * added again (stopped before the claim, its record of the move undone,
	 * as if it ended before that was written). */
	put(salt_path, saltmere_epub->data, saltmere_epub->len);
	axis_books_import_folder_test_hook(stop_at, "claim");
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET state = 'identifying', token = NULL, claim_name = NULL,"
		" dest_root_id = NULL, dest_dir = NULL, dest_name = NULL");
	expect_q(fx, "true true", "SELECT added_book || ' ' || (book_id IS NOT NULL) FROM book_import_item");
	run(fx);
	expect_state(fx, "saltmere.epub", "done");
	g_assert_false(exists(salt_path));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'added'"), ==, 1);

	/* A book this item added, removed since by a person: not added again,
	 * and the file waits. */
	put(tide_path, tide->data, tide->len);
	axis_books_import_folder_test_hook(stop_at, "claim");
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	book = n(fx, "SELECT book_id FROM book_import_item WHERE path = 'tidewater.epub' AND state = 'placing'");
	g_assert_cmpint(book, >, 0);
	tide_title = n(fx, "SELECT title_id FROM book WHERE id = (SELECT book_id FROM book_import_item"
		" WHERE path = 'tidewater.epub' AND state = 'placing')");
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET state = 'identifying', token = NULL, claim_name = NULL,"
		" dest_root_id = NULL, dest_dir = NULL, dest_name = NULL WHERE path = 'tidewater.epub'");
	g_assert_true(axis_books_remove(fx->books, book, "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "tidewater.epub", "waiting not_added");
	removed_text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = 'tidewater.epub'");
	g_assert_nonnull(strstr(removed_text, "which this folder added to Books once and which was removed since"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_true(exists(tide_path));

	/* placing, and the file nowhere (a person took it away meanwhile): it
	 * waits, naming the places Axis looked; once a look no longer sees it,
	 * it is gone. */
	g_assert_true(axis_books_import_item_choose(fx->books, item_of(fx, "tidewater.epub"), tide_title, "root",
		&error));
	g_assert_no_error(error);
	axis_books_import_folder_test_hook(stop_at, "claim");
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "tidewater.epub", "placing");
	g_assert_cmpint(g_unlink(tide_path), ==, 0);
	run(fx);
	expect_state(fx, "tidewater.epub", "waiting lost");
	lost_text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = 'tidewater.epub'");
	g_assert_nonnull(strstr(lost_text, "Axis cannot find the file it was moving. It looked for tidewater.epub in "
		"the import folder, for .axis-work/.axis-import-"));
	g_assert_nonnull(strstr(lost_text, "and for Cy Placeholder/Tidewater Almanac/Tidewater Almanac - Cy "
		"Placeholder.epub in "));
	later(fx, 60);
	run(fx);
	expect_state(fx, "tidewater.epub", "gone lost");

	/* placing: stopped before the claim (the file at its first name), after
	 * it (in the work area) and after its place (at the destination, with no
	 * record). */
	restart_at(fx, "claim", tide_again, "tidewater.epub");
	restart_at(fx, "claimed", orchard, "Bo Sample/orchard.epub");
	axis_test_db_exec(fx->t->db, "DELETE FROM book_import_item");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 3);
	/* Each book added once. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book b WHERE (SELECT count(*) FROM book_event e"
		" WHERE e.book_id = b.id AND e.kind = 'added') <> 1"), ==, 0);
}

/* 5.40, the place: a file given its name in the destination, and the run
 * ended before its record; the next run records it, by its SHA-256. */
static void
test_restart_placed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('y');

	restart_at(fx, "placed", epub, "saltmere.epub");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'added'"), ==, 1);
}

/* 5.41: Four levels, 10,000 entries a look, 1,000 waiting. */
static void
test_bounds(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('z');
	g_autofree gchar *deep = inbox_path(fx, "1/2/3/4/deep.epub");
	g_autofree gchar *deeper = inbox_path(fx, "1/2/3/4/5/deeper.epub");
	g_autofree gchar *crowd = inbox_path(fx, "crowd");
	g_autofree gchar *last = inbox_path(fx, "zzz/last.epub");
	g_autofree gchar *more = inbox_path(fx, "more.epub");
	guint i;

	/* Four levels: the fifth is listed once as too deep, not read. */
	put(deep, epub->data, epub->len);
	put(deeper, epub->data, epub->len);
	run(fx);
	expect_q(fx, "1/2/3/4/5 too_deep,1/2/3/4/deep.epub book", "SELECT string_agg(path || ' ' || kind, ','"
		" ORDER BY path) FROM book_import_item");
	axis_test_db_exec(fx->t->db, "DELETE FROM book_import_item");
	g_assert_cmpint(g_unlink(deep), ==, 0);
	g_assert_cmpint(g_unlink(deeper), ==, 0);

	/* 10,000 entries a look: the rest on the next. */
	g_assert_cmpint(g_mkdir(crowd, 0755), ==, 0);
	for (i = 0; i < AXIS_IMPORT_WATCH_MAX_ENTRIES + 10; i++) {
		g_autofree gchar *name = g_strdup_printf("%s/note-%05u.txt", crowd, i);
		gint fd = open(name, O_WRONLY | O_CREAT | O_EXCL, 0644);

		g_assert_cmpint(fd, >=, 0);
		close(fd);
	}
	put(last, epub->data, epub->len);
	run(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE path = 'zzz/last.epub'"), ==, 0);
	expect_q(fx, "t", "SELECT look_cursor <> '' FROM book_import_folder");
	run(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE path = 'zzz/last.epub'"), ==, 1);
	expect_q(fx, "", "SELECT look_cursor FROM book_import_folder");
	g_assert_cmpint(n(fx, "SELECT others FROM book_import_folder"), ==, AXIS_IMPORT_WATCH_MAX_ENTRIES + 10);

	for (i = 0; i < AXIS_IMPORT_WATCH_MAX_ENTRIES + 10; i++) {
		g_autofree gchar *name = g_strdup_printf("%s/note-%05u.txt", crowd, i);

		g_assert_cmpint(g_unlink(name), ==, 0);
	}
	g_assert_cmpint(g_rmdir(crowd), ==, 0);

	/* 1,000 waiting: a new file is listed, not read, until fewer wait. */
	/* (Rows of files that a look never sees: kept, as if seen.) */
	axis_test_db_exec(fx->t->db, "INSERT INTO book_import_item (root_id, volume_id, path, kind, format, state, reason,"
		" waiting_since, seen_pass, match_rules) SELECT r.id, r.volume_id, 'waits-' || g, 'book', 'epub', 'waiting',"
		" 'no_book', now(), 1000000000, " G_STRINGIFY(AXIS_BOOKS_MATCH_RULES) " FROM library_root r,"
		" generate_series(1, 1000) g WHERE r.mode = 'import'");
	put(more, epub->data, epub->len);
	run(fx);
	expect_state(fx, "more.epub", "waiting too_many");
	expect_q(fx, "t", "SELECT sha256 IS NULL FROM book_import_item WHERE path = 'more.epub'");
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET state = 'dismissed', finished_at = now()"
		" WHERE path = 'waits-1'");
	run(fx);
	expect_state(fx, "more.epub", "settling");
}

/* ── 5.42 ───────────────────────────────────────────────────────── */

/* @rel on @volume refused as an import folder of @type, saying @part. */
static void
refused_as_import(
	Fixture       *fx,
	gint64         volume,
	const gchar   *rel,
	AxisMediaType  type,
	const gchar   *part
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_build_filename(fx->disk, rel, NULL);
	gint64 id = 0;

	if (rel[0] != '\0' && rel[0] != '.')
		(void)g_mkdir_with_parents(dir, 0755);
	if (axis_storage_add_root_mode(fx->t->storage, volume, rel, type, "Refused", AXIS_ROOT_MODE_IMPORT, &id, &error))
		g_error("\"%s\" was taken as an import folder", rel);
	g_assert_nonnull(error);
	if (part != NULL && strstr(error->message, part) == NULL)
		g_error("\"%s\": \"%s\" does not say \"%s\"", rel, error->message, part);
}

/* 5.42: The kind refused at a volume's top, under `.axis-*`, over or under
 * another library folder, for anything but Books, and for a folder whose
 * files or books Axis keeps; the scanner leaves an import folder out. */
static void
test_kind_refused(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	g_autofree gchar *kept_file = NULL;
	g_autoptr(GByteArray) epub = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'k');
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 shelf2 = axis_test_library_add_root(fx->t, volume2, disk2, "shelf", AXIS_MEDIA_BOOKS);
	gint64 job = 0;
	guint i;

	kept_file = g_build_filename(disk2, "shelf", "Cy Placeholder", "Tidewater Almanac", "Tidewater Almanac.epub",
		NULL);
	/* The rules, as the forms ask them. */
	g_assert_nonnull(strstr(axis_storage_root_mode_refusal(AXIS_MEDIA_BOOKS, "", AXIS_ROOT_MODE_IMPORT),
		"The import folder must be a folder inside the disk, not the top of the disk"));
	g_assert_nonnull(strstr(axis_storage_root_mode_refusal(AXIS_MEDIA_MOVIES, "Inbox", AXIS_ROOT_MODE_IMPORT),
		"Only a library folder for Books or Music can be an import folder."));
	g_assert_null(axis_storage_root_mode_refusal(AXIS_MEDIA_BOOKS, "Inbox", AXIS_ROOT_MODE_IMPORT));
	{
		static const gchar *const axis_own[] = { ".axis-work", ".axis-work/in", ".axis-recycle/books",
			".axis-converted", "Media/.axis-x" };

		for (i = 0; i < G_N_ELEMENTS(axis_own); i++)
			g_assert_nonnull(axis_storage_root_mode_refusal(AXIS_MEDIA_BOOKS, axis_own[i], AXIS_ROOT_MODE_IMPORT));
	}

	/* And as storage refuses them: the top of a disk (one with no other
	 * folder, so that only the kind refuses it), Axis's own folders, over
	 * and under another library folder, and for Movies and TV. */
	refused_as_import(fx, volume2, "", AXIS_MEDIA_BOOKS, "not the top of the disk");
	refused_as_import(fx, fx->volume_id, ".axis-work", AXIS_MEDIA_BOOKS, ".axis-");
	refused_as_import(fx, fx->volume_id, ".axis-recycle/in", AXIS_MEDIA_BOOKS, NULL);
	refused_as_import(fx, fx->volume_id, SHELF "/in", AXIS_MEDIA_BOOKS, NULL);
	refused_as_import(fx, fx->volume_id, INBOX "/deeper", AXIS_MEDIA_BOOKS, NULL);
	{
		g_autofree gchar *above = g_build_filename(fx->disk, "all", "films", NULL);

		g_assert_cmpint(g_mkdir_with_parents(above, 0755), ==, 0);
		(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "all/films", AXIS_MEDIA_MOVIES);
		refused_as_import(fx, fx->volume_id, "all", AXIS_MEDIA_BOOKS, NULL);
	}
	refused_as_import(fx, fx->volume_id, "film-inbox", AXIS_MEDIA_MOVIES, "Only a library folder for Books");
	refused_as_import(fx, fx->volume_id, "tv-inbox", AXIS_MEDIA_TV, "Only a library folder for Books");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_root WHERE mode = 'import'"), ==, 1);

	/* A folder that an import folder files into stays one Axis keeps. */
	{
		AxisBooksImportFolderSettings settings;

		run(fx);
		memset(&settings, 0, sizeof(settings));
		settings.dest_root_id = fx->shelf;
		settings.add_books = TRUE;
		g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
		g_assert_no_error(error);
	}
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->shelf, AXIS_ROOT_MODE_HANDOVER, &error));
	g_assert_nonnull(strstr(error->message, "1 import folder files its books into this folder"));
	g_clear_error(&error);
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->shelf, AXIS_ROOT_MODE_IMPORT, &error));
	g_clear_error(&error);
	/* A folder with the library's files, or that books have, does not become
	 * one. */
	put(kept_file, epub->data, epub->len);
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO library_file (root_id, volume_id, rel_path, kind, size,"
			" mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads,"
			" state, first_seen_generation, last_seen_generation, changed_generation) VALUES (%" G_GINT64_FORMAT ", %"
			G_GINT64_FORMAT ", 'Cy Placeholder/Tidewater Almanac/Tidewater Almanac.epub', 'other', %u, 1600000000, 0,"
			" 1600000000, 0, 1, 1, false, false, false, 'present', 1, 1, 1)", shelf2, volume2, epub->len);

		axis_test_db_exec(fx->t->db, sql);
	}
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, shelf2, AXIS_ROOT_MODE_IMPORT, &error));
	g_assert_nonnull(strstr(error->message, "that Axis keeps in its library, and Axis moves what is put into an "
		"import folder out of it"));
	g_clear_error(&error);
	axis_test_db_exec(fx->t->db, "DELETE FROM library_file");
	{
		g_autofree gchar *sql = g_strdup_printf("WITH t AS (INSERT INTO meta_title (kind, title, provider,"
			" provider_id) VALUES ('book', 'Made-up Shelf Book', 'openlibrary', 'OL9399999W') RETURNING id)"
			" INSERT INTO book (title_id, profile_id, root_id) SELECT t.id, (SELECT min(id) FROM book_profile), %"
			G_GINT64_FORMAT " FROM t", shelf2);

		axis_test_db_exec(fx->t->db, sql);
	}
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, shelf2, AXIS_ROOT_MODE_IMPORT, &error));
	g_assert_nonnull(strstr(error->message, "1 book has this folder as its library folder, and an import folder is no "
		"book's folder"));
	g_clear_error(&error);

	/* The scanner: never asked to, and never scheduled. */
	g_assert_false(axis_library_request_scan(fx->t->library, fx->inbox, &job, &error));
	g_assert_nonnull(strstr(error->message, "Book inbox is an import folder, which Axis does not scan"));
	g_clear_error(&error);
	g_assert_false(axis_library_scan_root(fx->t->library, fx->inbox, NULL, NULL, &error));
	g_assert_nonnull(error);
	g_clear_error(&error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_scan WHERE root_id = (SELECT id FROM library_root"
		" WHERE mode = 'import')"), <=, 0);
}

/* ── The review of the import folder (pull request 137) ─────────── */

/* The latest item of @path, its reason's text holds @part. */
#define expect_text(fx, path, part) \
	expect_in((fx), (part), "SELECT reason_text FROM book_import_item WHERE path = '%s' ORDER BY id DESC LIMIT 1", \
		(path))

/* The notice of @kind and @subject among @items, or NULL. */
static const AxisAttentionItem *
notice_of(
	GPtrArray   *items,
	const gchar *kind,
	gint64       subject
){
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, subject);
	guint i;

	for (i = 0; i < items->len; i++) {
		const AxisAttentionItem *item = g_ptr_array_index(items, i);

		if (strcmp(item->kind, kind) == 0 && strcmp(item->subject, text) == 0)
			return item;
	}
	return NULL;
}

/* R1: a file's own title is never overruled by its folders' names.  One
 * that says it is "Lantern Hours" in the folder of "The Saltmere Ledger"
 * waits for a person with the folders' book offered (and nothing is added
 * when the person's choice cannot be recorded, item 11); one that gives no
 * title of its own is filed by its folders. */
static void
test_folder_names_differ(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) lantern = axis_test_books_epub("Lantern Hours", "Ann Example", NULL, NULL, 12000, 'A');
	g_autoptr(GByteArray) untitled = axis_test_books_epub(NULL, NULL, NULL, NULL, 12000, 'B');
	g_autofree gchar *dropped = inbox_path(fx, "Ann Example/The Saltmere Ledger/lantern-hours.epub");
	g_autofree gchar *bare = inbox_path(fx, "Bo Sample - A Quiet Orchard/untitled.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *orchard = NULL;
	g_autofree gchar *placed = NULL;
	gint64 id;
	gint64 title;

	put(dropped, lantern->data, lantern->len);
	settle(fx);
	expect_state(fx, "Ann Example/The Saltmere Ledger/lantern-hours.epub", "waiting folder_differs");
	expect_text(fx, "Ann Example/The Saltmere Ledger/lantern-hours.epub", "The file says it is \"Lantern Hours\" by "
		"Ann Example, which Axis did not find, and its folders name \"The Saltmere Ledger\" by Ann Example: Axis "
		"does not file it by its folders' names. Choose its book.");
	expect_q(fx, "The Saltmere Ledger by Ann Example", "SELECT candidates->0->>'l' FROM book_import_item");
	g_assert_true(same_bytes(dropped, lantern->data, lantern->len));
	g_assert_false(exists(filed));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);

	/* A film or a series is no book, though its id is sent as the choice
	 * (add-books-module, task 12.4): refused, nothing added, and the file
	 * still waits for its book. */
	id = item_of(fx, "Ann Example/The Saltmere Ledger/lantern-hours.epub");
	{
		static const gchar *const kinds[] = { "film", "series" };
		guint i;

		for (i = 0; i < G_N_ELEMENTS(kinds); i++) {
			g_autofree gchar *sql = g_strdup_printf("INSERT INTO meta_title (kind, title, provider, provider_id) VALUES ('%s',"
				" 'Made-up Harbour Lights', 'tmdb', '99%u') RETURNING id", kinds[i], i);
			gint64 other = n(fx, sql);

			g_assert_false(axis_books_import_item_choose(fx->books, id, other, "root", &error));
			g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
			g_assert_cmpstr(error->message, ==, "that title is not a book");
			g_clear_error(&error);
		}
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	expect_state(fx, "Ann Example/The Saltmere Ledger/lantern-hours.epub", "waiting folder_differs");

	/* A choice whose record cannot be written adds no book. */
	title = n(fx, "SELECT (candidates->0->>'t')::bigint FROM book_import_item");
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_refuse_choice() RETURNS trigger LANGUAGE plpgsql AS $$"
		" BEGIN IF OLD.state = 'waiting' AND NEW.state = 'identifying' THEN RAISE EXCEPTION 'refused for the test';"
		" END IF; RETURN NEW; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_refuse_choice BEFORE UPDATE ON book_import_item FOR EACH ROW"
		" EXECUTE FUNCTION test_refuse_choice()");
	g_assert_false(axis_books_import_item_choose(fx->books, id, title, "root", &error));
	g_assert_nonnull(error);
	g_clear_error(&error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	axis_test_db_exec(fx->t->db, "DROP TRIGGER test_refuse_choice ON book_import_item");
	/* The person's choice: filed as that book. */
	g_assert_true(axis_books_import_item_choose(fx->books, id, title, "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "Ann Example/The Saltmere Ledger/lantern-hours.epub", "done");
	g_assert_true(same_bytes(filed, lantern->data, lantern->len));

	/* No title of its own: its folders say which book it is. */
	put(bare, untitled->data, untitled->len);
	later(fx, 130);
	settle(fx);
	expect_state(fx, "Bo Sample - A Quiet Orchard/untitled.epub", "done");
	placed = q(fx, "SELECT dest_dir || '/' || dest_name FROM book_import_item WHERE state = 'done'"
		" AND path = 'Bo Sample - A Quiet Orchard/untitled.epub'");
	g_assert_nonnull(strstr(placed, "A Quiet Orchard"));
	orchard = shelf_path(fx, placed);
	g_assert_true(same_bytes(orchard, untitled->data, untitled->len));
}

/* R6: an ISBN of another book than the file says it is is not trusted:
 * the file waits with both books offered, the ISBN's first.  A file whose
 * ISBN is of the book it says it is is filed by it. */
static void
test_isbn_differs(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) wrong = axis_test_books_epub("Lantern Hours", "Dee Nobody", AXIS_TEST_BOOKS_EBOOK, NULL,
		12000, 'C');
	g_autoptr(GByteArray) right = axis_test_books_epub("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_EBOOK,
		NULL, 12000, 'D');
	g_autofree gchar *dropped = inbox_path(fx, "lantern-hours.epub");
	g_autofree gchar *second = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);

	put(dropped, wrong->data, wrong->len);
	settle(fx);
	expect_state(fx, "lantern-hours.epub", "waiting isbn_differs");
	expect_text(fx, "lantern-hours.epub", "The file's ISBN is that of another book than the file says it is, so Axis does "
		"not trust the ISBN: choose the book it is.");
	expect_q(fx, "The Saltmere Ledger by Ann Example", "SELECT candidates->0->>'l' FROM book_import_item");
	/* The provider's answer about the ISBN, by which the page tells which of
	 * the books offered it is the ISBN of. */
	expect_q(fx, "t", "SELECT result_ids[1] = (SELECT (candidates->0->>'t')::bigint FROM book_import_item) FROM meta_search"
		" WHERE provider = 'openlibrary' AND kind = 'book' AND lookup = 'find' AND query = 'isbn:" AXIS_TEST_BOOKS_EBOOK "'"
		" AND year = 0");
	g_assert_true(exists(dropped));
	g_assert_false(exists(filed));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);

	put(second, right->data, right->len);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, "saltmere.epub", "done");
	g_assert_true(same_bytes(filed, right->data, right->len));
	expect_state(fx, "lantern-hours.epub", "waiting isbn_differs");
}

/* A book that the import folder added, whose record has no cover, gets Open
 * Library's from the job books.covers. */
static void
test_cover(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = axis_test_books_epub("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_EBOOK, NULL,
		12000, 'D');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autoptr(GError) error = NULL;
	AxisBooksCoversReport report;

	put(dropped, epub->data, epub->len);
	settle(fx);
	expect_state(fx, "saltmere.epub", "done");
	expect_q(fx, "import_folder", "SELECT added_how FROM book");
	axis_test_books_lose_cover(fx->t->db);
	g_assert_true(axis_books_covers_run(fx->books, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.found, ==, 1);
	expect_q(fx, "openlibrary /b/id/9000001", "SELECT poster_provider || ' ' || poster_ref FROM meta_title"
		" WHERE provider = 'hardcover'");
}

/* Task 16.13: a file that waits because no one book fitted it is matched
 * once more when Axis has newer rules of matching than those it stopped by,
 * and not again after that; one that a person dismissed is left alone. */
static void
test_newer_rules(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) wrong = axis_test_books_epub("Lantern Hours", "Dee Nobody", AXIS_TEST_BOOKS_EBOOK, NULL,
		12000, 'C');
	g_autofree gchar *dropped = inbox_path(fx, "lantern-hours.epub");

	put(dropped, wrong->data, wrong->len);
	settle(fx);
	expect_state(fx, "lantern-hours.epub", "waiting isbn_differs");
	g_assert_cmpint(n(fx, "SELECT match_rules FROM book_import_item"), ==, AXIS_BOOKS_MATCH_RULES);

	/* By the rules of now: left as it is. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET reason_text = 'As it was.'");
	run(fx);
	expect_text(fx, "lantern-hours.epub", "As it was.");

	/* By older ones: matched once more. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET match_rules = 0");
	run(fx);
	expect_state(fx, "lantern-hours.epub", "waiting isbn_differs");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE reason_text = 'As it was.'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT match_rules FROM book_import_item"), ==, AXIS_BOOKS_MATCH_RULES);

	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET match_rules = 0, state = 'dismissed', finished_at = now()");
	run(fx);
	expect_state(fx, "lantern-hours.epub", "dismissed isbn_differs");
	g_assert_true(exists(dropped));
}

/* Section 19 of the tasks: a file that says nothing, or as its title only the
 * series and the number that its name gives too, is filed by its name; one
 * whose own title is another, or has a slip of the pen, waits with the book
 * offered, under a text that is true of it.  The first of them waited by the
 * rules before these, and is looked up once more by itself. */
static void
test_named_by_file(Fixture *fx, gconstpointer data)
{
	static const gchar *const first = "Cy Placeholder - [TIDES 03] - Tidewater Almanac (v5.0).epub";
	static const gchar *const second = "Bo Sample - [ORCHARDS, THE 06] - Quiet Orchard, A.epub";
	static const gchar *const other = "Cy Placeholder - Tidewater Almanac.epub";
	static const gchar *const near = "No book is exactly what this file says it is, but the one offered comes close. "
		"Choose it if it is the book.";
	g_autoptr(GByteArray) nothing = axis_test_books_epub(NULL, NULL, NULL, NULL, 12000, 'J');
	g_autoptr(GByteArray) place = axis_test_books_epub("Orchards VI, The", "Bo Sample", NULL, NULL, 12000, 'K');
	g_autoptr(GByteArray) silver = axis_test_books_epub("Silver Harbor", "Cy Placeholder", NULL, NULL, 12000, 'L');
	g_autoptr(GByteArray) slip = axis_test_books_epub("Tidewater Almanack", "Cy Placeholder", NULL, NULL, 12000, 'M');
	g_autoptr(GByteArray) nameless = axis_test_books_epub(NULL, NULL, NULL, NULL, 12000, 'N');
	g_autofree gchar *first_path = inbox_path(fx, first);
	g_autofree gchar *second_path = inbox_path(fx, second);
	g_autofree gchar *other_path = inbox_path(fx, other);
	g_autofree gchar *slip_path = inbox_path(fx, "slip.epub");
	g_autofree gchar *nameless_path = inbox_path(fx, "nameless.epub");

	put(other_path, silver->data, silver->len);
	put(slip_path, slip->data, slip->len);
	put(nameless_path, nameless->data, nameless->len);
	settle(fx);
	expect_state(fx, other, "waiting several");
	expect_text(fx, other, near);
	expect_q(fx, "Tidewater Almanac by Cy Placeholder", "SELECT string_agg(c->>'l', '; ') FROM book_import_item i,"
		" jsonb_array_elements(i.candidates) c WHERE i.path = 'Cy Placeholder - Tidewater Almanac.epub'");
	expect_state(fx, "slip.epub", "waiting several");
	expect_text(fx, "slip.epub", near);
	expect_q(fx, "Tidewater Almanac by Cy Placeholder", "SELECT string_agg(c->>'l', '; ') FROM book_import_item i,"
		" jsonb_array_elements(i.candidates) c WHERE i.path = 'slip.epub'");
	expect_state(fx, "nameless.epub", "waiting no_book");
	expect_text(fx, "nameless.epub", "The file gives no ISBN and no title, and its name and its folders do not name its "
		"book: choose its book.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);

	/* The first, read and stopped (the folder adds no book), as the rules
	 * before these left it. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_folder SET add_books = false");
	put(first_path, nothing->data, nothing->len);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, first, "waiting not_added");
	axis_test_db_exec(fx->t->db, "UPDATE book_import_folder SET add_books = true");
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET reason = 'no_book', candidates = NULL,"
		" match_rules = 3 WHERE reason = 'not_added'");
	run(fx);
	expect_state(fx, first, "done");

	put(second_path, place->data, place->len);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, second, "done");
	g_assert_false(exists(first_path));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 2);
	expect_state(fx, other, "waiting several");
	g_assert_true(exists(other_path));
}

/* R2 and item 4: a file that Axis cannot move out of its folder waits once,
 * saying why, and is not read again each run: a folder Axis may not write
 * (permission denied), and one mounted apart from its disk. */
static void
test_cannot_move(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'E');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'F');
	g_autoptr(GByteArray) epub = saltmere('G');
	g_autofree gchar *mounted = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *refused = inbox_path(fx, "orchard.epub");
	g_autofree gchar *folder = inbox_path(fx, "locked");
	g_autofree gchar *locked = inbox_path(fx, "locked/saltmere.epub");
	g_autofree gchar *stamp = NULL;
	g_autofree gchar *again = NULL;
	g_autoptr(GPtrArray) items = NULL;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*was not claimed*");
	/* Mounted apart (as a bind mount of the folder alone would be). */
	put(mounted, tide->data, tide->len);
	axis_books_import_folder_test_claim_errno(EXDEV);
	settle(fx);
	expect_state(fx, "tidewater.epub", "waiting cannot_move");
	expect_text(fx, "tidewater.epub", "Axis cannot move files out of this folder: the folder is on another mount than "
		"the rest of its disk");
	/* Refused by the disk (permission denied). */
	put(refused, orchard->data, orchard->len);
	axis_books_import_folder_test_claim_errno(EACCES);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, "orchard.epub", "waiting cannot_move");
	expect_text(fx, "orchard.epub", "Axis cannot move files out of this folder: permission denied");
	axis_books_import_folder_test_claim_errno(0);
	g_assert_true(exists(mounted));
	g_assert_true(exists(refused));
	/* Said once: not read again, nor said again, each run. */
	stamp = q(fx, "SELECT string_agg(updated_at::text, ',' ORDER BY id) FROM book_import_item");
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	again = q(fx, "SELECT string_agg(updated_at::text, ',' ORDER BY id) FROM book_import_item");
	g_assert_cmpstr(stamp, ==, again);
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 2);
	g_assert_nonnull(strstr(((AxisAttentionItem *)g_ptr_array_index(items, 0))->tail, "Axis cannot move files out of "
		"the folder it is in"));
	/* Once the folder lets Axis, Try the import again files it. */
	g_assert_true(axis_books_import_item_retry(fx->books, item_of(fx, "tidewater.epub"), "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "tidewater.epub", "done");

	/* A folder of the import folder Axis may not write: as a person other
	 * than root sees it. */
	if (geteuid() == 0)
		return;
	put(locked, epub->data, epub->len);
	g_assert_cmpint(chmod(folder, 0555), ==, 0);
	settle(fx);
	expect_state(fx, "locked/saltmere.epub", "waiting cannot_move");
	expect_text(fx, "locked/saltmere.epub", "Axis cannot move files out of this folder: permission denied");
	g_assert_true(same_bytes(locked, epub->data, epub->len));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE path = 'locked/saltmere.epub'"), ==, 1);
	g_assert_cmpint(chmod(folder, 0755), ==, 0);
}

typedef struct
{
	Fixture    *fx;
	gchar      *path;
	GByteArray *with;
	gboolean    done;
} Retake;

/* Once claimed: the claimed file changes, and a new file takes its first
 * name, so that it cannot be named back. */
static gboolean
retake_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Retake *r = data;
	g_autofree gchar *claim = NULL;
	g_autofree gchar *path = NULL;
	gint fd;

	if (r->done || strcmp(stage, "claimed") != 0)
		return TRUE;
	r->done = TRUE;
	claim = q(r->fx, "SELECT claim_name FROM book_import_item WHERE id = %" G_GINT64_FORMAT, item_id);
	path = g_build_filename(r->fx->disk, ".axis-work", claim, NULL);
	fd = open(path, O_WRONLY);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pwrite(fd, "Z", 1, 3000), ==, 1);
	close(fd);
	put(r->path, r->with->data, r->with->len);
	return TRUE;
}

/* R3 and items 2 and 13: a claimed file that cannot be named back stays
 * recorded, held, and shown with where it is; the new file at its old name
 * is a new item; neither a person's buttons nor the folder's removal or
 * change of kind lose it; once a person moves it away, the row lets it go. */
static void
test_claim_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('H');
	g_autoptr(GByteArray) other = saltmere('I');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *claim = NULL;
	g_autofree gchar *claimed = NULL;
	g_autofree gchar *elsewhere = g_build_filename(fx->t->dir, "moved-away.epub", NULL);
	g_autofree gchar *where = NULL;
	g_autoptr(GPtrArray) items = NULL;
	const AxisAttentionItem *notice;
	gint64 first;
	Retake r;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*not named back*");
	put(dropped, epub->data, epub->len);
	memset(&r, 0, sizeof(r));
	r.fx = fx;
	r.path = dropped;
	r.with = other;
	axis_books_import_folder_test_hook(retake_at, &r);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(r.done);
	first = n(fx, "SELECT id FROM book_import_item WHERE state = 'held'");
	g_assert_cmpint(first, >, 0);
	expect_q(fx, "held changed", "SELECT state || ' ' || reason FROM book_import_item WHERE id = %" G_GINT64_FORMAT,
		first);
	claim = q(fx, "SELECT claim_name FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	claimed = g_build_filename(fx->disk, ".axis-work", claim, NULL);
	g_assert_true(exists(claimed));
	where = g_strdup_printf("Axis was moving this file and did not file it: it changed while Axis moved it. Axis "
		"could not put it back as saltmere.epub in the import folder Book inbox (another file has that name now), "
		"so it is at %s: move it where you want it.", claimed);
	expect_in(fx, where, "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	/* A person's buttons are refused for it. */
	g_assert_false(axis_books_import_item_dismiss(fx->books, first, "root", &error));
	g_assert_nonnull(strstr(error->message, "Axis keeps that file where its row says"));
	g_clear_error(&error);
	g_assert_false(axis_books_import_item_retry(fx->books, first, "root", &error));
	g_clear_error(&error);
	/* The folder keeps its kind and stays while it holds the file's record. */
	g_assert_false(axis_storage_remove_root(fx->t->storage, fx->inbox, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "keeps it in the work area of its disk"));
	g_clear_error(&error);
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->inbox, AXIS_ROOT_MODE_KEEP, &error));
	g_assert_nonnull(strstr(error->message, "then change its kind."));
	g_clear_error(&error);
	/* Its notice says where it is. */
	items = notices(fx);
	notice = notice_of(items, "books.import_folder", first);
	g_assert_nonnull(notice);
	g_assert_nonnull(strstr(notice->tail, "Axis could not finish or undo a move that did not end"));

	/* The new file at its old name: a new item, filed; the held one stays. */
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, "saltmere.epub", "done");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE path = 'saltmere.epub'"), ==, 2);
	expect_q(fx, claim, "SELECT claim_name FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_true(exists(claimed));

	/* Moved away by a person: let go, and the folder can go. */
	g_assert_cmpint(g_rename(claimed, elsewhere), ==, 0);
	run(fx);
	expect_q(fx, "gone", "SELECT state || coalesce(' ' || claim_name, '') FROM book_import_item WHERE id = %"
		G_GINT64_FORMAT, first);
	g_assert_true(axis_storage_remove_root(fx->t->storage, fx->inbox, &error));
	g_assert_no_error(error);
}

static gboolean
want_any(
	const gchar *name,
	gpointer     data
){
	return TRUE;
}

/* R4 and item 6: looks that go on from a cursor see every name once, a
 * name that is not UTF-8 among them: the walk goes in the cursor's order. */
static void
test_cursor_order(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "Zed.epub", "\xff" "odd.epub", "a.epub", "zz.epub" };
	g_autofree gchar *top_path = inbox_path(fx, "");
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *cursor = g_strdup("");
	g_autoptr(GString) odd = g_string_new(NULL);
	guint looks = 0;
	guint i;
	gint top;

	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *path = inbox_path(fx, names[i]);

		put(path, (const guint8 *)"x", 1);
	}
	top = open(top_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(top, >=, 0);
	do {
		g_autoptr(GError) error = NULL;
		AxisImportWatchResult result;
		AxisImportWatchLook how;

		memset(&how, 0, sizeof(how));
		how.cursor = cursor;
		how.max_entries = 1;
		how.wanted = want_any;
		g_assert_true(axis_import_watch_look(top, &how, &result, &error));
		g_assert_no_error(error);
		for (i = 0; i < result.entries->len; i++) {
			const AxisImportWatchEntry *entry = g_ptr_array_index(result.entries, i);

			g_assert_false(g_hash_table_contains(seen, entry->path));
			g_hash_table_add(seen, g_strdup(entry->path));
		}
		g_free(cursor);
		cursor = g_strdup(result.reached_end ? "" : result.cursor);
		axis_import_watch_result_clear(&result);
		g_assert_cmpuint(++looks, <, 20);
	} while (cursor[0] != '\0');
	close(top);
	g_assert_cmpuint(g_hash_table_size(seen), ==, 4);
	axis_library_name_encode(odd, names[1], strlen(names[1]));
	g_assert_true(g_str_has_prefix(odd->str, "\\x"));
	g_assert_true(g_hash_table_contains(seen, odd->str));
	g_assert_true(g_hash_table_contains(seen, "zz.epub"));
}

/* R5 and item 5: a path longer than a record holds stops nothing: its
 * folder is listed once as passed by, saying why, and the other files are
 * filed.  An entry that cannot be recorded, a file whose handling fails and
 * a folder whose run fails are each said so, and the rest go on. */
static void
test_one_fails(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('J');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'K');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'L');
	g_autoptr(GString) rel = g_string_new(NULL);
	g_autofree gchar *good = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *bad = inbox_path(fx, "bad.epub");
	g_autofree gchar *unrecorded = inbox_path(fx, "unrecorded.epub");
	g_autofree gchar *deep = NULL;
	g_autofree gchar *inbox2 = g_build_filename(fx->disk, "inbox2", NULL);
	g_autofree gchar *other = g_build_filename(fx->disk, "inbox2", "orchard.epub", NULL);
	g_autoptr(GPtrArray) items = NULL;
	gint64 second = 0;
	guint i;
	guint k;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*was not recorded*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*failed*");
	/* Four folders of 255 bytes that are not UTF-8 (1,020 bytes each as
	 * stored), and a file in the last: a path of 4,170 bytes. */
	for (k = 0; k < 4; k++) {
		if (k > 0)
			g_string_append_c(rel, '/');
		for (i = 0; i < 255; i++)
			g_string_append_c(rel, (gchar)(0x80 + (i + k) % 0x40));
	}
	g_string_append_c(rel, '/');
	for (i = 0; i < 20; i++)
		g_string_append_c(rel, (gchar)0x80);
	g_string_append(rel, "x.epub");
	deep = inbox_path(fx, rel->str);
	put(deep, epub->data, epub->len);
	put(good, epub->data, epub->len);
	/* A file whose handling fails, and an entry that cannot be recorded. */
	put(bad, tide->data, tide->len);
	put(unrecorded, tide->data, tide->len);
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_fail_one() RETURNS trigger LANGUAGE plpgsql AS $$"
		" BEGIN IF NEW.path = 'bad.epub' AND NEW.state = 'identifying' THEN RAISE EXCEPTION 'failed for the test';"
		" END IF; IF NEW.path = 'unrecorded.epub' THEN RAISE EXCEPTION 'not recorded for the test'; END IF;"
		" RETURN NEW; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_fail_one BEFORE INSERT OR UPDATE ON book_import_item"
		" FOR EACH ROW EXECUTE FUNCTION test_fail_one()");
	settle(fx);
	expect_state(fx, "saltmere.epub", "done");
	g_assert_false(exists(good));
	g_assert_true(exists(deep));
	expect_q(fx, "too_long refused too_long", "SELECT kind || ' ' || state || ' ' || reason FROM book_import_item"
		" WHERE kind = 'too_long'");
	expect_q(fx, "4083", "SELECT octet_length(path) FROM book_import_item WHERE kind = 'too_long'");
	expect_in(fx, "Axis could not record unrecorded.epub in this folder (", "SELECT look_problem FROM"
		" book_import_folder");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE path = 'unrecorded.epub'"), ==, 0);
	expect_q(fx, "failed true", "SELECT reason || ' ' || (next_try_at IS NOT NULL) FROM book_import_item"
		" WHERE path = 'bad.epub'");
	expect_text(fx, "bad.epub", "Axis could not handle this file: ");
	expect_text(fx, "bad.epub", "failed for the test");
	g_assert_true(exists(bad));
	g_assert_cmpuint(fx->report.failed, >=, 1);
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 1);
	g_assert_nonnull(strstr(((AxisAttentionItem *)g_ptr_array_index(items, 0))->tail, "Axis could not handle it, "
		"and tries again in an hour"));
	/* An hour on, it is tried again. */
	axis_test_db_exec(fx->t->db, "DROP TRIGGER test_fail_one ON book_import_item");
	later(fx, 3700);
	run(fx);
	expect_state(fx, "bad.epub", "done");

	/* A folder whose run fails: said on its card, and the next folder goes
	 * on. */
	axis_test_storage_mkdir(inbox2);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "inbox2", AXIS_MEDIA_BOOKS, "Second inbox",
		AXIS_ROOT_MODE_IMPORT, &second, &error));
	g_assert_no_error(error);
	run(fx);
	{
		g_autofree gchar *sql = g_strdup_printf("CREATE FUNCTION test_fail_folder() RETURNS trigger LANGUAGE"
			" plpgsql AS $$ BEGIN IF NEW.root_id = %" G_GINT64_FORMAT " AND NEW.looked_at IS DISTINCT FROM"
			" OLD.looked_at THEN RAISE EXCEPTION 'folder failed for the test'; END IF; RETURN NEW; END $$", fx->inbox);

		axis_test_db_exec(fx->t->db, sql);
	}
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_fail_folder BEFORE UPDATE ON book_import_folder FOR EACH ROW"
		" EXECUTE FUNCTION test_fail_folder()");
	put(other, orchard->data, orchard->len);
	settle(fx);
	g_assert_false(exists(other));
	expect_q(fx, "done", "SELECT state FROM book_import_item WHERE path = 'orchard.epub'");
	expect_in(fx, "Axis could not finish with this folder on its last run: ", "SELECT look_problem FROM"
		" book_import_folder WHERE root_id = %" G_GINT64_FORMAT, fx->inbox);
	axis_test_db_exec(fx->t->db, "DROP TRIGGER test_fail_folder ON book_import_folder");
}

/* Item 7: a run works for a bounded time, at least one file a folder, and
 * the next run goes on. */
static void
test_budget(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('M');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'N');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'O');
	g_autofree gchar *a = inbox_path(fx, "a.epub");
	g_autofree gchar *b = inbox_path(fx, "b.epub");
	g_autofree gchar *c = inbox_path(fx, "c.epub");

	put(a, epub->data, epub->len);
	put(b, tide->data, tide->len);
	put(c, orchard->data, orchard->len);
	axis_books_import_folder_test_budget(0);
	run(fx);
	g_assert_cmpuint(fx->report.worked, ==, 0);
	g_assert_cmpuint(fx->report.seen, ==, 3);
	later(fx, 130);
	run(fx);
	g_assert_cmpuint(fx->report.worked, ==, 1);
	expect_q(fx, "a.epub done,b.epub settling,c.epub settling", "SELECT string_agg(path || ' ' || state, ','"
		" ORDER BY path) FROM book_import_item");
	run(fx);
	g_assert_cmpuint(fx->report.worked, ==, 1);
	run(fx);
	expect_q(fx, "a.epub done,b.epub done,c.epub done", "SELECT string_agg(path || ' ' || state, ','"
		" ORDER BY path) FROM book_import_item");
	/* Without the bound of a test: all in one run. */
	axis_books_import_folder_test_budget(-1);
}

/* Item 11: Dismiss pressed while a run identifies the file stops its move. */
static gboolean
dismiss_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Fixture *fx = data;
	g_autoptr(GError) error = NULL;

	if (strcmp(stage, "identified") == 0) {
		g_assert_true(axis_books_import_item_dismiss(fx->books, item_id, "root", &error));
		g_assert_no_error(error);
	}
	return TRUE;
}

static void
test_dismissed_meanwhile(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('P');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);

	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(dismiss_at, fx);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "saltmere.epub", "dismissed");
	g_assert_true(same_bytes(dropped, epub->data, epub->len));
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	expect_q(fx, "t", "SELECT claim_name IS NULL FROM book_import_item");
}

/* Items 3 and 10: a copy to another disk whose folders cannot be flushed
 * keeps the file it was copied from, saying so once; so does one whose
 * claimed file changed before the last comparison; neither is read again,
 * and once a person removes the file the row lets it go. */
static void
test_copy_kept(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('Q');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'R');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'S');
	g_autofree gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *second = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *third = inbox_path(fx, "orchard.epub");
	g_autofree gchar *filed = g_build_filename(disk2, "shelf", FILED, NULL);
	g_autofree gchar *claimed = NULL;
	g_autofree gchar *stamp = NULL;
	g_autofree gchar *again = NULL;
	g_autoptr(GPtrArray) items = NULL;
	AxisBooksImportFolderSettings settings;
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 shelf2 = axis_test_library_add_root(fx->t, volume2, disk2, "shelf", AXIS_MEDIA_BOOKS);
	Change change;
	gint fd;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*not the one Axis copied*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*flushed*");
	run(fx);
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = shelf2;
	settings.add_books = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);

	/* The copy's folder not flushed after it got its name. */
	put(dropped, epub->data, epub->len);
	axis_volume_write_test_fail_publish_sync(TRUE);
	settle(fx);
	axis_volume_write_test_fail_publish_sync(FALSE);
	expect_state(fx, "saltmere.epub", "done claim_kept");
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_text(fx, "saltmere.epub", "could not be flushed to the disk");
	claimed = q(fx, "SELECT '%s/.axis-work/' || claim_name FROM book_import_item", fx->disk);
	g_assert_true(same_bytes(claimed, epub->data, epub->len));
	expect_text(fx, "saltmere.epub", claimed);
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 1);
	g_assert_nonnull(strstr(((AxisAttentionItem *)g_ptr_array_index(items, 0))->tail, "it is filed, but Axis kept "
		"the file it copied it from"));
	g_clear_pointer(&items, g_ptr_array_unref);
	/* Changed since: neither read nor said again. */
	fd = open(claimed, O_WRONLY);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pwrite(fd, "Z", 1, 3000), ==, 1);
	close(fd);
	stamp = q(fx, "SELECT updated_at::text || reason_text FROM book_import_item");
	later(fx, 60);
	run(fx);
	again = q(fx, "SELECT updated_at::text || reason_text FROM book_import_item");
	g_assert_cmpstr(stamp, ==, again);
	/* Removed by a person: let go. */
	g_assert_cmpint(g_unlink(claimed), ==, 0);
	run(fx);
	expect_q(fx, "done", "SELECT state || coalesce(' ' || reason, '') || coalesce(' ' || claim_name, '')"
		" FROM book_import_item");
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 0);
	g_clear_pointer(&items, g_ptr_array_unref);

	/* A folder that holds the copy not flushed. */
	put(second, tide->data, tide->len);
	axis_volume_write_test_fail_folder_sync(TRUE);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	axis_volume_write_test_fail_folder_sync(FALSE);
	expect_state(fx, "tidewater.epub", "done claim_kept");

	/* Recorded, then the claimed file changed before the last comparison:
	 * kept, said once. */
	put(third, orchard->data, orchard->len);
	memset(&change, 0, sizeof(change));
	change.fx = fx;
	change.stage = "recorded";
	axis_books_import_folder_test_hook(change_at, &change);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(change.done);
	g_free(claimed);
	claimed = q(fx, "SELECT '%s/.axis-work/' || claim_name FROM book_import_item WHERE path = 'orchard.epub'",
		fx->disk);
	expect_state(fx, "orchard.epub", "done claim_kept");
	expect_text(fx, "orchard.epub", "is not the same as what it copied any more, so Axis keeps it");
	g_free(stamp);
	stamp = q(fx, "SELECT updated_at::text FROM book_import_item WHERE path = 'orchard.epub'");
	later(fx, 60);
	run(fx);
	g_free(again);
	again = q(fx, "SELECT updated_at::text FROM book_import_item WHERE path = 'orchard.epub'");
	g_assert_cmpstr(stamp, ==, again);
	g_assert_true(exists(claimed));
}

typedef struct
{
	Fixture     *fx;
	const gchar *disk2;
	gboolean     whole;
	gchar       *away;
	GByteArray  *epub;
} Partial;

/* Before the copy: a partial copy of Axis's left in the Books folder (the
 * whole file, or half of it), the claimed file taken away by a person, and
 * the run ended there. */
static gboolean
partial_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Partial *p = data;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *claim = NULL;
	g_autofree gchar *partial = NULL;
	g_autofree gchar *claimed = NULL;

	if (strcmp(stage, "copy") != 0)
		return TRUE;
	temp = q(p->fx, "SELECT dest_temp FROM book_import_item WHERE id = %" G_GINT64_FORMAT, item_id);
	dir = q(p->fx, "SELECT dest_dir FROM book_import_item WHERE id = %" G_GINT64_FORMAT, item_id);
	claim = q(p->fx, "SELECT claim_name FROM book_import_item WHERE id = %" G_GINT64_FORMAT, item_id);
	partial = g_build_filename(p->disk2, "shelf", dir, temp, NULL);
	put(partial, p->epub->data, p->whole ? p->epub->len : p->epub->len / 2);
	claimed = g_build_filename(p->fx->disk, ".axis-work", claim, NULL);
	g_assert_cmpint(g_rename(claimed, p->away), ==, 0);
	return FALSE;
}

/* Item 9: a copy that ended part way leaves nothing of Axis's in the Books
 * folder: a partial copy is removed when the item ends lost, and a whole
 * one whose claimed file a person took away is the copy there is, and is
 * filed. */
static void
test_partial_copy(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('T');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'U');
	g_autofree gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *second = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *title_dir = g_build_filename(disk2, "shelf", "Ann Example", "The Saltmere Ledger", NULL);
	g_autofree gchar *tide_filed = g_build_filename(disk2, "shelf", "Cy Placeholder", "Tidewater Almanac",
		"Tidewater Almanac - Cy Placeholder.epub", NULL);
	AxisBooksImportFolderSettings settings;
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 shelf2 = axis_test_library_add_root(fx->t, volume2, disk2, "shelf", AXIS_MEDIA_BOOKS);
	Partial p;

	run(fx);
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = shelf2;
	settings.add_books = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);

	memset(&p, 0, sizeof(p));
	p.fx = fx;
	p.disk2 = disk2;
	p.away = g_build_filename(fx->t->dir, "taken-away.epub", NULL);
	p.epub = epub;
	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(partial_at, &p);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "saltmere.epub", "placing");
	g_assert_cmpuint(entries_of(title_dir), ==, 1);
	run(fx);
	expect_state(fx, "saltmere.epub", "waiting lost");
	g_assert_cmpuint(entries_of(title_dir), ==, 0);
	g_free(p.away);

	p.whole = TRUE;
	p.away = g_build_filename(fx->t->dir, "taken-away-too.epub", NULL);
	p.epub = tide;
	put(second, tide->data, tide->len);
	axis_books_import_folder_test_hook(partial_at, &p);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "tidewater.epub", "placing");
	run(fx);
	expect_state(fx, "tidewater.epub", "done");
	g_assert_true(same_bytes(tide_filed, tide->data, tide->len));
	g_free(p.away);
}

/* Item 12: a look that finds three new files makes a notice of each; one
 * that finds more makes one, naming the count and the first three, linking
 * to the rows that wait, and ending when they are settled. */
static void
test_notice_groups(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *junk = g_malloc0(12000);
	g_autoptr(GPtrArray) items = NULL;
	const AxisAttentionItem *group = NULL;
	const gchar *const first[] = { "a.epub", "b.epub", "c.epub" };
	const gchar *const more[] = { "d.epub", "e.epub", "f.epub", "g.epub", "h.epub" };
	guint i;

	memset(junk, 'z', 12000);
	for (i = 0; i < G_N_ELEMENTS(first); i++) {
		g_autofree gchar *path = inbox_path(fx, first[i]);

		put(path, (const guint8 *)junk, 12000);
	}
	settle(fx);
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 3);
	for (i = 0; i < items->len; i++)
		g_assert_cmpstr(((AxisAttentionItem *)g_ptr_array_index(items, i))->kind, ==, "books.import_folder");
	g_clear_pointer(&items, g_ptr_array_unref);

	for (i = 0; i < G_N_ELEMENTS(more); i++) {
		g_autofree gchar *path = inbox_path(fx, more[i]);

		put(path, (const guint8 *)junk, 12000);
	}
	later(fx, 130);
	settle(fx);
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 4);
	for (i = 0; i < items->len; i++) {
		if (strcmp(((AxisAttentionItem *)g_ptr_array_index(items, i))->kind, "books.import_folder_group") == 0)
			group = g_ptr_array_index(items, i);
	}
	g_assert_nonnull(group);
	g_assert_cmpuint(group->count, ==, 5);
	g_assert_cmpstr(group->name, ==, "d.epub, e.epub, f.epub");
	g_assert_cmpstr(group->href, ==, "/books/import-folder#waiting");
	g_assert_cmpint(g_ascii_strtoll(group->subject, NULL, 10), ==, item_of(fx, "d.epub"));
	g_clear_pointer(&items, g_ptr_array_unref);
	/* Settled one by one: the one notice counts down, then ends. */
	for (i = 0; i + 1 < G_N_ELEMENTS(more); i++) {
		g_assert_true(axis_books_import_item_dismiss(fx->books, item_of(fx, more[i]), "root", &error));
		g_assert_no_error(error);
	}
	items = notices(fx);
	group = NULL;
	for (i = 0; i < items->len; i++) {
		if (strcmp(((AxisAttentionItem *)g_ptr_array_index(items, i))->kind, "books.import_folder_group") == 0)
			group = g_ptr_array_index(items, i);
	}
	g_assert_nonnull(group);
	g_assert_cmpuint(group->count, ==, 1);
	g_assert_cmpstr(group->name, ==, "h.epub");
	g_assert_nonnull(strstr(group->text, "One file that Axis found among others in the import folder Book inbox"));
	g_assert_nonnull(strstr(group->tail, "See why on the page."));
	g_assert_null(strstr(group->tail, "Choose"));
	g_clear_pointer(&items, g_ptr_array_unref);
	g_assert_true(axis_books_import_item_dismiss(fx->books, item_of(fx, "h.epub"), "root", &error));
	g_assert_no_error(error);
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 3);
}


/* ── The second review (pull request 137) ───────────────────────── */

/* A file that stays held: the claimed file of "saltmere.epub" changed and
 * another file took its first name.  Returns the held item's id, and the
 * claimed file's path in *@claimed_out. */
static gint64
make_held(
	Fixture  *fx,
	gchar   **claimed_out
){
	g_autoptr(GByteArray) epub = saltmere('H');
	g_autoptr(GByteArray) other = saltmere('I');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *claim = NULL;
	gint64 first;
	Retake r;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*not named back*");
	put(dropped, epub->data, epub->len);
	memset(&r, 0, sizeof(r));
	r.fx = fx;
	r.path = dropped;
	r.with = other;
	axis_books_import_folder_test_hook(retake_at, &r);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(r.done);
	first = n(fx, "SELECT id FROM book_import_item WHERE state = 'held'");
	g_assert_cmpint(first, >, 0);
	claim = q(fx, "SELECT claim_name FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	*claimed_out = g_build_filename(fx->disk, ".axis-work", claim, NULL);
	g_assert_true(exists(*claimed_out));
	return first;
}

/* The title of Tidewater Almanac, as the provider's answer offers it (no
 * book is added, and the file that offered it is dismissed). */
static gint64
tide_title_of(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'k');
	g_autofree gchar *path = inbox_path(fx, "offer.epub");
	AxisBooksImportFolderSettings settings;
	gint64 title;

	run(fx);
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = fx->shelf;
	settings.add_books = FALSE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
	put(path, epub->data, epub->len);
	settle(fx);
	expect_state(fx, "offer.epub", "waiting not_added");
	title = n(fx, "SELECT (candidates->0->>'t') FROM book_import_item WHERE path = 'offer.epub'");
	g_assert_cmpint(title, >, 0);
	g_assert_true(axis_books_import_item_dismiss(fx->books, item_of(fx, "offer.epub"), "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(g_unlink(path), ==, 0);
	settings.add_books = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
	return title;
}

typedef struct
{
	Fixture  *fx;
	gint64    title;
	gboolean  done;
} Choose;

/* Once, while a file is being identified: a person chooses its book. */
static gboolean
choose_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Choose *c = data;
	g_autoptr(GError) error = NULL;

	if (c->done || strcmp(stage, "identify") != 0)
		return TRUE;
	c->done = TRUE;
	g_assert_true(axis_books_import_item_choose(c->fx->books, item_id, c->title, "root", &error));
	g_assert_no_error(error);
	return TRUE;
}

/* S1: a person's Choose while a run identifies the file is not
 * overwritten by the run's own find, and a provider that does not answer
 * does not push a chosen file back. */
static void
test_choose_during_identify(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('c');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *chosen_dir = shelf_path(fx, "Cy Placeholder/Tidewater Almanac");
	Choose c;

	memset(&c, 0, sizeof(c));
	c.fx = fx;
	c.title = tide_title_of(fx);
	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(choose_at, &c);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(c.done);
	/* The person's book, and no other added. */
	expect_q(fx, "Tidewater Almanac", "SELECT t.title FROM book_import_item i JOIN book b ON b.id = i.book_id"
		" JOIN meta_title t ON t.id = b.title_id WHERE i.path = 'saltmere.epub'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 1);
	run(fx);
	expect_state(fx, "saltmere.epub", "done");
	expect_q(fx, "Cy Placeholder/Tidewater Almanac", "SELECT dest_dir FROM book_import_item WHERE path = 'saltmere.epub'");
	g_assert_cmpuint(entries_of(chosen_dir), ==, 1);
}

/* S1: a provider that does not answer does not push back a file whose book a
 * person chose meanwhile. */
static void
test_choose_provider_down(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('d');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	Choose c;

	memset(&c, 0, sizeof(c));
	c.fx = fx;
	c.title = tide_title_of(fx);
	axis_test_plex_clear_routes(fx->ol->api);
	axis_test_plex_set_handler(fx->ol->api, unavailable, NULL);
	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(choose_at, &c);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(c.done);
	expect_q(fx, "t", "SELECT next_try_at IS NULL AND reason IS NULL AND book_id IS NOT NULL FROM book_import_item"
		" WHERE path = 'saltmere.epub'");
	run(fx);
	expect_state(fx, "saltmere.epub", "done");
}

/* P1 and S3: a disk with a file that an import folder holds, or is moving,
 * is not removed. */
static void
test_remove_volume_refused(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *claimed = NULL;
	g_autofree gchar *elsewhere = g_build_filename(fx->t->dir, "moved-away.epub", NULL);
	gint64 first = make_held(fx, &claimed);
	gint64 rows = n(fx, "SELECT count(*) FROM book_import_item");

	g_assert_false(axis_storage_remove_volume(fx->t->storage, fx->volume_id, FALSE, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "keeps it in the work area of its disk"));
	g_clear_error(&error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item"), ==, rows);
	expect_q(fx, "held", "SELECT state FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_true(exists(claimed));
	/* Once the file is away, the row lets go and the disk can be removed. */
	g_assert_cmpint(g_rename(claimed, elsewhere), ==, 0);
	run(fx);
	expect_q(fx, "gone", "SELECT state FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	axis_books_import_folder_test_hook(stop_at, "place");
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE state = 'placing'"), ==, 1);
	g_assert_false(axis_storage_remove_volume(fx->t->storage, fx->volume_id, FALSE, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
}

/* P2: a link, or a listing, at a held file's old path does not rewrite what
 * the held row says. */
static void
test_held_text_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *claimed = NULL;
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 first = make_held(fx, &claimed);

	before = q(fx, "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_cmpint(g_unlink(dropped), ==, 0);
	g_assert_cmpint(symlink("/etc/hostname", dropped), ==, 0);
	later(fx, 70);
	run(fx);
	after = q(fx, "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_cmpstr(before, ==, after);
	expect_q(fx, "held", "SELECT state FROM book_import_item WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE path = 'saltmere.epub'"), ==, 2);
}

typedef struct
{
	Fixture     *fx;
	const gchar *disk2;
	gchar       *away;
	GByteArray  *epub;
	gboolean     whole;
} Copy;

/* At "copy": a copy at the temporary name (half of the file, or whole),
 * the claimed file taken away when @away is set, and the run ends. */
static gboolean
copy_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Copy *w = data;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *claim = NULL;
	g_autofree gchar *partial = NULL;
	g_autofree gchar *claimed = NULL;

	if (strcmp(stage, "copy") != 0)
		return TRUE;
	temp = q(w->fx, "SELECT dest_temp FROM book_import_item WHERE id = %" G_GINT64_FORMAT, item_id);
	dir = q(w->fx, "SELECT dest_dir FROM book_import_item WHERE id = %" G_GINT64_FORMAT, item_id);
	claim = q(w->fx, "SELECT claim_name FROM book_import_item WHERE id = %" G_GINT64_FORMAT, item_id);
	partial = g_build_filename(w->disk2, "shelf", dir, temp, NULL);
	put(partial, w->epub->data, w->whole ? w->epub->len : w->epub->len / 2);
	if (w->away != NULL) {
		claimed = g_build_filename(w->fx->disk, ".axis-work", claim, NULL);
		g_assert_cmpint(g_rename(claimed, w->away), ==, 0);
	}
	return FALSE;
}

/* A second disk with a Books folder, the import folder filing to it. */
static gchar *
second_shelf(
	Fixture *fx,
	gint64  *shelf2_out
){
	g_autoptr(GError) error = NULL;
	gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 shelf2 = axis_test_library_add_root(fx->t, volume2, disk2, "shelf", AXIS_MEDIA_BOOKS);
	AxisBooksImportFolderSettings settings;

	run(fx);
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = shelf2;
	settings.add_books = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
	if (shelf2_out != NULL)
		*shelf2_out = shelf2;
	return disk2;
}

/* P4 and S2: a copy verified whole on another disk, its claimed file gone
 * and its name taken: the copy is kept, held, shown, and never removed. */
static void
test_whole_copy_kept(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('W');
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *title_dir = NULL;
	g_autofree gchar *taken = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *copy = NULL;
	g_autoptr(GPtrArray) items = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;
	gint64 shelf2 = 0;
	Copy w;

	disk2 = second_shelf(fx, &shelf2);
	title_dir = g_build_filename(disk2, "shelf", "Ann Example", "The Saltmere Ledger", NULL);
	taken = g_build_filename(title_dir, "The Saltmere Ledger - Ann Example.epub", NULL);
	memset(&w, 0, sizeof(w));
	w.fx = fx;
	w.disk2 = disk2;
	w.away = g_build_filename(fx->t->dir, "taken-away.epub", NULL);
	w.epub = epub;
	w.whole = TRUE;
	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(copy_at, &w);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "saltmere.epub", "placing");
	put(taken, (const guint8 *)"someone else's file", 19);
	run(fx);
	expect_state(fx, "saltmere.epub", "held copy_kept");
	id = item_of(fx, "saltmere.epub");
	temp = q(fx, "SELECT dest_temp FROM book_import_item WHERE id = %" G_GINT64_FORMAT, id);
	copy = g_build_filename(title_dir, temp, NULL);
	g_assert_true(same_bytes(copy, epub->data, epub->len));
	g_assert_true(same_bytes(taken, (const guint8 *)"someone else's file", 19));
	expect_q(fx, "t", "SELECT claim_name IS NULL FROM book_import_item WHERE id = %" G_GINT64_FORMAT, id);
	expect_text(fx, "saltmere.epub", "The Saltmere Ledger - Ann Example.epub");
	expect_text(fx, "saltmere.epub", temp);
	/* Said again and again, never removed, never forgotten. */
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, "saltmere.epub", "held copy_kept");
	g_assert_true(same_bytes(copy, epub->data, epub->len));
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 1);
	g_assert_nonnull(strstr(((AxisAttentionItem *)g_ptr_array_index(items, 0))->tail, "keeps the file where the page "
		"says"));
	/* A person's buttons are refused for it, and it blocks the removal of the
	 * import folder, of the Books folder it is in, and of the disk. */
	g_assert_false(axis_storage_remove_root(fx->t->storage, shelf2, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "or keeps its copy here under a temporary name"));
	g_clear_error(&error);
	g_assert_false(axis_books_import_item_dismiss(fx->books, id, "root", &error));
	g_clear_error(&error);
	g_assert_false(axis_storage_remove_root(fx->t->storage, fx->inbox, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	{
		g_autofree gchar *sql = g_strdup_printf("SELECT volume_id FROM library_root WHERE id = %" G_GINT64_FORMAT,
			shelf2);

		g_assert_false(axis_storage_remove_volume(fx->t->storage, n(fx, sql), FALSE, &error));
	}
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	/* Moved away by a person: let go. */
	g_assert_cmpint(g_unlink(copy), ==, 0);
	run(fx);
	expect_state(fx, "saltmere.epub", "gone copy_kept");
	g_free(w.away);
}

/* P3: a destination changed while a move is stopped leaves no partial copy
 * of Axis's in the old Books folder. */
static void
test_old_destination_partial(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('P');
	g_autofree gchar *disk2 = second_shelf(fx, NULL);
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *old_dir = g_build_filename(disk2, "shelf", "Ann Example", "The Saltmere Ledger", NULL);
	AxisBooksImportFolderSettings settings;
	Copy w;

	memset(&w, 0, sizeof(w));
	w.fx = fx;
	w.disk2 = disk2;
	w.epub = epub;
	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(copy_at, &w);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_cmpuint(entries_of(old_dir), ==, 1);
	/* The destination changed back to the Books folder of disk one. */
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = fx->shelf;
	settings.add_books = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
	run(fx);
	g_assert_cmpuint(entries_of(old_dir), ==, 0);
	expect_state(fx, "saltmere.epub", "done");
	{
		g_autofree gchar *filed = shelf_path(fx, FILED);

		g_assert_true(same_bytes(filed, epub->data, epub->len));
	}
}

/* P5 and S4: on the same disk, a file of the same bytes at the destination
 * name that is not the moved file is another file: the claimed file is given
 * back, not left in the work area with its claim cleared. */
static void
test_same_bytes_other_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('X');
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);

	put(dropped, epub->data, epub->len);
	axis_books_import_folder_test_hook(stop_at, "place");
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "saltmere.epub", "placing");
	put(filed, epub->data, epub->len);
	run(fx);
	expect_state(fx, "saltmere.epub", "waiting name_taken");
	g_assert_true(same_bytes(dropped, epub->data, epub->len));
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	expect_q(fx, "t", "SELECT claim_name IS NULL FROM book_import_item");
}

/* The fact that a copy is not known to be on the disk is saved with the
 * record: a stop right after it never lets the next run remove the file it
 * was copied from, and a restart that finds the copy named flushes the
 * whole chain of folders, saving the same fact when it cannot. */
static void
test_not_flushed_saved(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('N');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'M');
	g_autofree gchar *disk2 = second_shelf(fx, NULL);
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *second = inbox_path(fx, "tidewater.epub");
	g_autofree gchar *claimed = NULL;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*flushed*");
	put(dropped, epub->data, epub->len);
	axis_volume_write_test_fail_publish_sync(TRUE);
	axis_books_import_folder_test_hook(stop_at, "recorded");
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	axis_volume_write_test_fail_publish_sync(FALSE);
	expect_state(fx, "saltmere.epub", "done claim_kept");
	claimed = q(fx, "SELECT '%s/.axis-work/' || claim_name FROM book_import_item", fx->disk);
	g_assert_true(exists(claimed));
	run(fx);
	later(fx, 130);
	run(fx);
	g_assert_true(same_bytes(claimed, epub->data, epub->len));
	expect_state(fx, "saltmere.epub", "done claim_kept");

	/* Published, not recorded; the restart cannot flush the folders. */
	put(second, tide->data, tide->len);
	axis_books_import_folder_test_hook(stop_at, "placed");
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "tidewater.epub", "placing");
	axis_volume_write_test_fail_folder_sync(TRUE);
	run(fx);
	axis_volume_write_test_fail_folder_sync(FALSE);
	expect_state(fx, "tidewater.epub", "done claim_kept");
	{
		g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);

		g_assert_cmpuint(entries_of(work), ==, 2);
	}
}

/* ── Cleaning up after filing ───────────────────────────────────── */

/* The made-up MOBI of "The Saltmere Ledger", past 10 KiB. */
static GByteArray *
saltmere_mobi(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *seed = NULL;
	GByteArray *mobi = g_byte_array_new();
	gsize length = 0;

	g_assert_true(g_file_get_contents(CORPUS "fuzz-book-mobi/ok-saltmere", &seed, &length, &error));
	g_byte_array_append(mobi, (const guint8 *)seed, length);
	while (mobi->len < 12 * 1024)
		g_byte_array_append(mobi, (const guint8 *)"\0\0\0\0\0\0\0\0", 8);
	return mobi;
}

/* Where a file of the import folder is in the recycle folder of the disk. */
static gchar *
recycled_path(
	Fixture     *fx,
	const gchar *rel
){
	return g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, INBOX, rel, NULL);
}

/* The same, kept until the test ends. */
static const gchar *
in_recycle(
	Fixture     *fx,
	const gchar *rel
){
	gchar *path = recycled_path(fx, rel);

	g_ptr_array_add(fx->paths, path);
	return path;
}

static const gchar *
in_inbox(
	Fixture     *fx,
	const gchar *rel
){
	gchar *path = inbox_path(fx, rel);

	g_ptr_array_add(fx->paths, path);
	return path;
}

static void
put_text(
	Fixture     *fx,
	const gchar *rel,
	const gchar *text
){
	g_autofree gchar *path = inbox_path(fx, rel);

	put(path, (const guint8 *)text, strlen(text));
}

/* A sparse file of @size bytes. */
static void
put_sparse(
	const gchar *path,
	goffset      size
){
	g_autofree gchar *dir = g_path_get_dirname(path);
	gint fd;

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(ftruncate(fd, size), ==, 0);
	close(fd);
}

/* The five values of the file of the item @id as its row has them (what a
 * page shows), or zeros. */
static AxisImportWatchValues
shown_of(
	Fixture *fx,
	gint64   id
){
	g_autofree gchar *text = q(fx, "SELECT dev || ' ' || inode || ' ' || size_bytes || ' ' || mtime_ns || ' ' ||"
		" ctime_ns FROM book_import_item WHERE id = %" G_GINT64_FORMAT, id);
	g_auto(GStrv) parts = text != NULL ? g_strsplit(text, " ", -1) : NULL;
	AxisImportWatchValues values;

	memset(&values, 0, sizeof(values));
	if (parts != NULL && g_strv_length(parts) == 5) {
		values.dev = (guint64)g_ascii_strtoll(parts[0], NULL, 10);
		values.ino = (guint64)g_ascii_strtoll(parts[1], NULL, 10);
		values.size = (guint64)g_ascii_strtoll(parts[2], NULL, 10);
		values.mtime_ns = g_ascii_strtoll(parts[3], NULL, 10);
		values.ctime_ns = g_ascii_strtoll(parts[4], NULL, 10);
	}
	return values;
}

/* A person's delete of @ids (at most 4), as the page showed them now. */
static gboolean
delete_shown(
	Fixture                 *fx,
	gint64                   root_id,
	const gint64            *ids,
	guint                    n_ids,
	AxisBooksImportDeleted  *deleted,
	GError                 **error
){
	AxisImportWatchValues shown[4];
	guint i;

	g_assert_cmpuint(n_ids, <=, G_N_ELEMENTS(shown));
	for (i = 0; i < n_ids; i++)
		shown[i] = shown_of(fx, ids[i]);
	return axis_books_import_items_delete(fx->books, root_id, ids, shown, n_ids, NULL, "root", deleted, error);
}

/* 5.80: The best format of a drop is filed, and the rest of it cleaned up:
 * of a MOBI and an EPUB of one book in one folder, met MOBI first, the EPUB
 * is filed (the profile names EPUB first), the MOBI goes to the recycle
 * folder as a second copy, with the cover and the .opf beside them, and the
 * folder, empty then, is removed; the import folder stays. */
static void
test_best_format(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('q');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *m = inbox_path(fx, "Drop/a saltmere.mobi");
	g_autofree gchar *e = inbox_path(fx, "Drop/b saltmere.epub");
	g_autofree gchar *drop = inbox_path(fx, "Drop");
	g_autofree gchar *top = g_build_filename(fx->disk, INBOX, NULL);
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *in_recycle = recycled_path(fx, "Drop/a saltmere.mobi");
	g_autofree gchar *cover = recycled_path(fx, "Drop/cover.jpg");
	g_autofree gchar *opf = recycled_path(fx, "Drop/metadata.opf");

	put(m, mobi->data, mobi->len);
	put(e, epub->data, epub->len);
	put_text(fx, "Drop/cover.jpg", "not really a jpeg");
	put_text(fx, "Drop/metadata.opf", "<package/>");
	settle(fx);
	expect_state(fx, "Drop/b saltmere.epub", "done");
	expect_state(fx, "Drop/a saltmere.mobi", "gone second_copy");
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_q(fx, "epub", "SELECT string_agg(format, ',') FROM book_file");
	/* In the recycle folder, under its path in the import folder. */
	g_assert_true(same_bytes(in_recycle, mobi->data, mobi->len));
	g_assert_true(same_bytes(cover, (const guint8 *)"not really a jpeg", 17));
	g_assert_true(same_bytes(opf, (const guint8 *)"<package/>", 10));
	g_assert_false(exists(drop));
	g_assert_true(g_file_test(top, G_FILE_TEST_IS_DIR));
	g_assert_cmpuint(fx->report.removed, ==, 3);
	/* Each recorded, to be deleted from there after two days. */
	expect_q(fx, "companion inbox/Drop/cover.jpg,companion inbox/Drop/metadata.opf,second_copy inbox/Drop/a saltmere.mobi",
		"SELECT string_agg(m.kind || ' ' || c.original_path, ',' ORDER BY m.kind, c.original_path)"
		" FROM book_import_removal m JOIN import_recycle c ON c.id = m.recycle_id WHERE c.state = 'kept'"
		" AND c.how = 'moved' AND c.import_id IS NULL AND c.label IS NULL"
		" AND c.remove_after BETWEEN now() + interval '47 hours' AND now() + interval '49 hours'");
	expect_q(fx, ".axis-recycle/inbox/Drop/a saltmere.mobi", "SELECT recycle_path FROM import_recycle"
		" WHERE original_path = 'inbox/Drop/a saltmere.mobi'");
	/* The book's history says so. */
	expect_q(fx, "A second copy, MOBI, was removed from the import folder Book inbox (Drop/a saltmere.mobi): Axis "
		"moved it to the recycle folder of its disk, and deletes it from there after 2 days.",
		"SELECT text FROM book_event WHERE kind = 'copy_removed'");
	expect_in(fx, "A second copy of a book that has a file: Axis moved it to the recycle folder of its disk",
		"SELECT reason_text FROM book_import_item WHERE path = 'Drop/a saltmere.mobi'");
	/* Nothing waits, and nothing more happens a day on. */
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 0);
	}
	later(fx, 86400 + 60);
	run(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE tidy"), ==, 0);
}

/* 5.81: A file that comes after its book has one never replaces the book's
 * file: the MOBI filed first stays the book's file; an EPUB dropped later,
 * a format the profile would rather have, waits for a person, a day on too
 * (review S4); a MOBI dropped later goes to the recycle folder. */
static void
test_later_copy_never_replaces(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('r');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *m = inbox_path(fx, "First/saltmere.mobi");
	g_autofree gchar *e = inbox_path(fx, "Later/saltmere.epub");
	g_autofree gchar *again = inbox_path(fx, "Again/saltmere.mobi");
	g_autofree gchar *filed = shelf_path(fx, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.mobi");
	g_autoptr(GPtrArray) items = NULL;
	const AxisAttentionItem *notice;

	put(m, mobi->data, mobi->len);
	settle(fx);
	g_assert_true(same_bytes(filed, mobi->data, mobi->len));
	g_assert_false(exists(in_inbox(fx, "First")));
	put(e, epub->data, epub->len);
	put_text(fx, "Later/cover.jpg", "cover");
	later(fx, 60);
	settle(fx);
	expect_state(fx, "Later/saltmere.epub", "duplicate better_format");
	expect_in(fx, "A better format than the file Axis has: Axis never replaces a book's file by itself. This book "
		"already has a file (", "SELECT reason_text FROM book_import_item WHERE path = 'Later/saltmere.epub'");
	expect_in(fx, ": Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.mobi, MOBI), and this file is "
		"EPUB, which the format profile of this folder (Ebook, any format) puts before it. The file stays here: select "
		"Force import to file it in place of the book's file, delete it if you do not want it, or dismiss it.", "SELECT reason_text FROM book_import_item WHERE path ="
		" 'Later/saltmere.epub'");
	g_assert_true(same_bytes(e, epub->data, epub->len));
	g_assert_true(exists(in_inbox(fx, "Later/cover.jpg")));
	g_assert_true(same_bytes(filed, mobi->data, mobi->len));
	expect_q(fx, "mobi", "SELECT string_agg(format, ',') FROM book_file");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	items = notices(fx);
	notice = notice_of(items, "books.import_folder", item_of(fx, "Later/saltmere.epub"));
	g_assert_nonnull(notice);
	g_assert_nonnull(strstr(notice->tail, "it is a better format than its book's file, and Axis never replaces a "
		"book's file by itself"));
	/* A later MOBI, the book's own format: a second copy, removed. */
	put(again, mobi->data, mobi->len);
	later(fx, 60);
	settle(fx);
	expect_state(fx, "Again/saltmere.mobi", "gone second_copy");
	g_assert_true(exists(in_recycle(fx, "Again/saltmere.mobi")));
	g_assert_false(exists(in_inbox(fx, "Again")));
	expect_in(fx, "A second copy, MOBI, was removed from the import folder Book inbox (Again/saltmere.mobi)",
		"SELECT text FROM book_event WHERE kind = 'copy_removed'");
	/* The EPUB still waits, a day on. */
	later(fx, 86400 + 60);
	run(fx);
	expect_state(fx, "Later/saltmere.epub", "duplicate better_format");
	g_assert_true(same_bytes(e, epub->data, epub->len));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
}

/* 5.82: What is left of a filed book goes: the small files in its folder
 * and in the folders below it, those folders once empty, then each folder
 * above that is empty then, never the import folder itself.  A folder above
 * is never looked through: a .DS_Store in it, and a folder of wallpapers
 * beside the book's folder, stay, and keep it (review S1).  A folder below
 * that Axis emptied goes at once, not a settle time on: the module's clock
 * is less than the settle time ahead of the moves here (review S5). */
static void
test_leftovers_and_parents(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('s');
	g_autofree gchar *author = inbox_path(fx, "Ann Example");
	g_autofree gchar *book = inbox_path(fx, "Ann Example/The Saltmere Ledger");
	g_autofree gchar *top = g_build_filename(fx->disk, INBOX, NULL);
	g_autofree gchar *readme = inbox_path(fx, "readme.txt");

	put(in_inbox(fx, "Ann Example/The Saltmere Ledger/saltmere.epub"), epub->data, epub->len);
	put_text(fx, "Ann Example/The Saltmere Ledger/cover.JPG", "cover");
	put_text(fx, "Ann Example/The Saltmere Ledger/Thumbs.db", "thumbs");
	put_text(fx, "Ann Example/The Saltmere Ledger/release.nfo", "nfo");
	put_text(fx, "Ann Example/The Saltmere Ledger/Extras/back.png", "back");
	put_text(fx, "Ann Example/The Saltmere Ledger/Extras/Deeper/spine.png", "spine");
	put_text(fx, "Ann Example/.DS_Store", "ds");
	put_text(fx, "Ann Example/Wallpapers/wall.png", "wall");
	put_text(fx, "readme.txt", "a file at the top");
	/* A look now; the next one four seconds on, its clock 118 seconds ahead:
	 * the book settled (122 seconds), a folder Axis empties less than the
	 * settle time (120 seconds) old by the run's clock. */
	run(fx);
	g_usleep(4 * G_USEC_PER_SEC);
	later(fx, 118);
	run(fx);
	expect_state(fx, "Ann Example/The Saltmere Ledger/saltmere.epub", "done");
	g_assert_false(exists(book));
	g_assert_true(exists(in_recycle(fx, "Ann Example/The Saltmere Ledger/cover.JPG")));
	g_assert_true(exists(in_recycle(fx, "Ann Example/The Saltmere Ledger/Thumbs.db")));
	g_assert_true(exists(in_recycle(fx, "Ann Example/The Saltmere Ledger/release.nfo")));
	g_assert_true(exists(in_recycle(fx, "Ann Example/The Saltmere Ledger/Extras/back.png")));
	g_assert_true(exists(in_recycle(fx, "Ann Example/The Saltmere Ledger/Extras/Deeper/spine.png")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 5);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_removal WHERE kind = 'companion' AND item_id IS NULL"),
		==, 5);
	g_assert_cmpuint(fx->report.folders_removed, ==, 3);
	/* The folder above, and what is in it, stay. */
	g_assert_true(g_file_test(author, G_FILE_TEST_IS_DIR));
	g_assert_true(exists(in_inbox(fx, "Ann Example/.DS_Store")));
	g_assert_true(exists(in_inbox(fx, "Ann Example/Wallpapers/wall.png")));
	g_assert_false(exists(in_recycle(fx, "Ann Example/.DS_Store")));
	g_assert_true(g_file_test(top, G_FILE_TEST_IS_DIR));
	g_assert_true(exists(readme));
	/* A day on too. */
	later(fx, 86400 + 60);
	run(fx);
	g_assert_true(exists(in_inbox(fx, "Ann Example/.DS_Store")));
	g_assert_true(exists(in_inbox(fx, "Ann Example/Wallpapers/wall.png")));
	g_assert_true(exists(readme));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 5);
}

/* 5.83: A folder that still holds a book file that waits keeps everything:
 * once a person deletes that file, the rest goes. */
static void
test_waiting_keeps_folder(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('t');
	g_autofree gchar *junk = g_malloc0(12000);
	g_autofree gchar *folder = inbox_path(fx, "Shelf");
	g_autofree gchar *cover = inbox_path(fx, "Shelf/cover.jpg");
	AxisBooksImportDeleted deleted;
	gint64 id;

	memset(junk, 'x', 12000);
	put(in_inbox(fx, "Shelf/saltmere.epub"), epub->data, epub->len);
	put(in_inbox(fx, "Shelf/junk.epub"), (const guint8 *)junk, 12000);
	put_text(fx, "Shelf/cover.jpg", "cover");
	settle(fx);
	expect_state(fx, "Shelf/saltmere.epub", "done");
	expect_q(fx, "refused", "SELECT state FROM book_import_item WHERE path = 'Shelf/junk.epub'");
	g_assert_true(exists(cover));
	later(fx, 86400 + 60);
	run(fx);
	g_assert_true(exists(cover));
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	/* Deleted by a person: the file, then what is left. */
	id = item_of(fx, "Shelf/junk.epub");
	memset(&deleted, 0, sizeof(deleted));
	g_assert_true(delete_shown(fx, fx->inbox, &id, 1, &deleted, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(deleted.removed, ==, 1);
	axis_books_import_deleted_clear(&deleted);
	expect_state(fx, "Shelf/junk.epub", "gone deleted");
	expect_in(fx, "Deleted by root: Axis moved the file to the recycle folder of its disk", "SELECT reason_text"
		" FROM book_import_item WHERE path = 'Shelf/junk.epub'");
	expect_q(fx, "person root", "SELECT kind || ' ' || by_user FROM book_import_removal");
	g_assert_true(exists(in_recycle(fx, "Shelf/junk.epub")));
	run(fx);
	g_assert_false(exists(folder));
	g_assert_true(exists(in_recycle(fx, "Shelf/cover.jpg")));
}

/* ── What the card of a file tells (section 20 of the tasks) ────── */

/* An EPUB by Ann Example of @pages pages, with contents that name three
 * novels. */
static GByteArray *
three_novels(
	const gchar *title,
	guint        pages
){
	static const gchar nav[] = "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\">"
		"<body><nav epub:type=\"toc\"><ol><li><a href=\"a\">Harbor \"One\"</a><ol><li><a href=\"b\">Chapter 1</a></li></ol>"
		"</li><li><a href=\"c\">Harbor &lt;Two&gt;</a></li><li><a href=\"d\">Harbor Three</a></li></ol></nav></body></html>";
	g_autofree gchar *text = g_strnfill(pages * (gsize)AXIS_BOOK_FILE_PAGE_BYTES - strlen(nav), 'a');
	AxisTestEpubPart parts[] = {
		{ "OEBPS/nav.xhtml", "application/xhtml+xml", "nav", FALSE, FALSE, nav, 0 },
		{ "OEBPS/one.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, text, 0 }
	};

	return axis_test_epub_build(title, NULL, parts, G_N_ELEMENTS(parts), NULL);
}

#define NOVELS "[\"Harbor \\\"One\\\"\", \"Harbor <Two>\", \"Harbor Three\"]"
#define INSIDE "SELECT coalesce(pages::text, '-') || ' ' || coalesce(contents::text, '-') FROM book_import_item" \
	" WHERE path = '%s' ORDER BY id DESC LIMIT 1"

/* The file at @path (%NULL once done) with another in its place when the first
 * file of a run is identified. */
typedef struct
{
	const gchar *path;
	GByteArray  *with;
} Replaced;

static gboolean
replaced_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Replaced *r = data;

	(void)item_id;
	if (r->path != NULL && strcmp(stage, "identify") == 0) {
		put(r->path, r->with->data, r->with->len);
		r->path = NULL;
	}
	return TRUE;
}

/* A file that is read has its length and the first entries of its contents
 * kept; one that has none, that it has none.  One that waited before Axis
 * kept them is not read for them by a look, only when it is looked for again,
 * and only while it is the file that was read; a file that changes loses
 * them until it is read again. */
static void
test_length_and_contents(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) novels = three_novels("Harbor Nights", 1500);
	g_autoptr(GByteArray) shorter = three_novels("Harbor Nights", 300);
	g_autoptr(GByteArray) plain = axis_test_books_epub("Lantern Hours", "Dee Nobody", NULL, NULL, 12000, 'P');
	g_autoptr(GError) error = NULL;
	const gchar *path = in_inbox(fx, "harbor.epub");
	Replaced change;
	gint64 id;

	put(path, novels->data, novels->len);
	put(in_inbox(fx, "a.epub"), plain->data, plain->len);
	settle(fx);
	expect_state(fx, "harbor.epub", "waiting no_book");
	expect_q(fx, "1500 " NOVELS, INSIDE, "harbor.epub");
	expect_q(fx, "- []", INSIDE, "a.epub");

	/* As the migration leaves the files that wait. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET pages = NULL, contents = NULL");
	later(fx, 130);
	run(fx);
	expect_q(fx, "- -", INSIDE, "harbor.epub");
	id = item_of(fx, "harbor.epub");
	g_assert_true(axis_books_import_item_retry(fx->books, id, "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "harbor.epub", "waiting no_book");
	expect_q(fx, "1500 " NOVELS, INSIDE, "harbor.epub");
	expect_q(fx, "- -", INSIDE, "a.epub");

	/* Another file than the one that was read, put there after the run
	 * looked at the folder: nothing of it is kept. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET pages = NULL, contents = NULL, state = 'identifying',"
		" reason = NULL, reason_text = NULL");
	change.path = path;
	change.with = shorter;
	axis_books_import_folder_test_hook(replaced_at, &change);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_null(change.path);
	expect_q(fx, "- []", INSIDE, "a.epub");
	expect_q(fx, "- -", INSIDE, "harbor.epub");

	/* A file that changed is read again, and nothing of the read before
	 * stays meanwhile. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET pages = 1500, contents = '[\"Old\"]'"
		" WHERE state NOT IN ('done', 'dismissed', 'gone')");
	put(path, novels->data, novels->len);
	run(fx);
	expect_q(fx, "- -", INSIDE, "harbor.epub");
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_q(fx, "1500 " NOVELS, INSIDE, "harbor.epub");
}

/* A file refused as broken, or as not its format, that has blank parts says
 * so, and that it has to be got again; not one that has few, nor before it is
 * refused. */
static void
test_blank_parts(Fixture *fx, gconstpointer data)
{
	const gsize block = AXIS_BOOK_FILE_BLANK_BLOCK;
	g_autoptr(GByteArray) epub = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 40 * block, 'h');
	g_autoptr(GByteArray) mobi = g_byte_array_new();

	/* Without its end, and from the tenth block on five or two blank
	 * blocks. */
	g_byte_array_set_size(epub, 40 * block);
	memset(epub->data + 10 * block, 0, 5 * block);
	put(in_inbox(fx, "holes.epub"), epub->data, epub->len);
	memset(epub->data + 12 * block, 'h', 3 * block);
	put(in_inbox(fx, "cut.epub"), epub->data, epub->len);
	/* Its start is blank: no MOBI header. */
	g_byte_array_set_size(mobi, 10 * block);
	memset(mobi->data, 'm', mobi->len);
	memset(mobi->data, 0, block);
	put(in_inbox(fx, "start.mobi"), mobi->data, mobi->len);
	settle(fx);
	expect_state(fx, "holes.epub", "settling");
	expect_q(fx, "0", "SELECT count(*) FROM book_import_item WHERE path = 'holes.epub' AND reason_text IS NOT NULL");
	expect_state(fx, "start.mobi", "refused not_format");
	expect_text(fx, "start.mobi", "Parts of this file are blank, as in a download that did not finish: get it again. Axis "
		"does not file it: it is not a Mobipocket book: it has no BOOKMOBI header.");
	later(fx, 130);
	run(fx);
	expect_state(fx, "holes.epub", "refused broken");
	expect_in(fx, "Parts of this file are blank, as in a download that did not finish: get it again. Axis does not file it: "
		"its ZIP ", "SELECT reason_text FROM book_import_item WHERE path = 'holes.epub'");
	expect_state(fx, "cut.epub", "refused broken");
	expect_in(fx, "it is broken, or was cut short", "SELECT reason_text FROM book_import_item WHERE path = 'cut.epub'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE path = 'cut.epub' AND reason_text LIKE '%blank%'"), ==,
		0);
}

/* A .prc file that is a Mobipocket book inside is filed as a MOBI, whose EPUB
 * copy is queued; any other is passed by and listed so, with no notice,
 * whatever its size, and is not read again while it stays as it is. */
static void
test_prc(Fixture *fx, gconstpointer data)
{
	static const gchar *const listed = "SELECT kind || ' ' || state || ' ' || reason || ' ' || coalesce(format, '-')"
		" FROM book_import_item WHERE path = 'program.PRC' ORDER BY id DESC LIMIT 1";
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *filed = shelf_path(fx, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.mobi");
	g_autofree gchar *other = g_strnfill(12000, 'x');
	g_autofree gchar *before = NULL;
	g_autoptr(GPtrArray) items = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;

	put(in_inbox(fx, "Saltmere/saltmere.prc"), mobi->data, mobi->len);
	put(in_inbox(fx, "program.PRC"), (const guint8 *)other, 2000);
	settle(fx);
	g_assert_false(exists(in_inbox(fx, "Saltmere/saltmere.prc")));
	g_assert_true(same_bytes(filed, mobi->data, mobi->len));
	expect_q(fx, "mobi import_folder", "SELECT format || ' ' || came FROM book_file");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion"), ==, 1);
	expect_q(fx, "not_book refused not_book -", "%s", listed);
	expect_text(fx, "program.PRC", "A .prc file that is not a Mobipocket book, but something else of a Palm handheld, such "
		"as a program: passed by.");
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 0);

	/* The next looks find it as it was, also once it is dismissed. */
	before = q(fx, "SELECT id || ' ' || updated_at FROM book_import_item WHERE path = 'program.PRC'");
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_q(fx, before, "SELECT id || ' ' || updated_at FROM book_import_item WHERE path = 'program.PRC'");
	id = item_of(fx, "program.PRC");
	g_assert_true(axis_books_import_item_dismiss(fx->books, id, "root", &error));
	g_assert_no_error(error);
	run(fx);
	g_assert_cmpint(item_of(fx, "program.PRC"), ==, id);

	/* Changed into a book: a second copy of this one, which goes. */
	put(in_inbox(fx, "program.PRC"), mobi->data, mobi->len);
	run(fx);
	expect_state(fx, "program.PRC", "settling");
	later(fx, 130);
	run(fx);
	expect_state(fx, "program.PRC", "gone second_copy");
	g_assert_true(exists(in_recycle(fx, "program.PRC")));
}

/* The clean-up after a filed book: a .prc file that is no book stays, as any
 * file that Axis does not know, and the covers beside it go; one that is a
 * book, which a person dismissed, keeps its folder as it is. */
static void
test_prc_beside(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'u');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'v');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *other = g_strnfill(12000, 'x');
	g_autoptr(GError) error = NULL;

	put(in_inbox(fx, "Tide/tidewater.epub"), tide->data, tide->len);
	put(in_inbox(fx, "Tide/program.prc"), (const guint8 *)other, 12000);
	put_text(fx, "Tide/cover.jpg", "cover");
	settle(fx);
	expect_state(fx, "Tide/tidewater.epub", "done");
	expect_state(fx, "Tide/program.prc", "refused not_book");
	g_assert_false(exists(in_inbox(fx, "Tide/cover.jpg")));
	g_assert_true(exists(in_recycle(fx, "Tide/cover.jpg")));
	g_assert_true(exists(in_inbox(fx, "Tide/program.prc")));

	/* A person dismissed it: it is no file that waits, but a book's. */
	put(in_inbox(fx, "Orchard/saltmere.prc"), mobi->data, mobi->len);
	put_text(fx, "Orchard/cover.jpg", "cover");
	run(fx);
	g_assert_true(axis_books_import_item_dismiss(fx->books, item_of(fx, "Orchard/saltmere.prc"), "root", &error));
	g_assert_no_error(error);
	put(in_inbox(fx, "Orchard/orchard.epub"), orchard->data, orchard->len);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, "Orchard/orchard.epub", "done");
	g_assert_true(exists(in_inbox(fx, "Orchard/cover.jpg")));
	g_assert_true(exists(in_inbox(fx, "Orchard/saltmere.prc")));
}

/* 5.84: A file Axis does not know, a large image, a .txt file over 64 KiB
 * (review S1), a link and an archive stay, and keep their folders; an
 * archive keeps the small files beside it too.  An empty folder that never
 * held a file the look listed stays, two days on (review d). */
static void
test_unknown_and_archive_stay(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'u');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'v');
	g_autoptr(GByteArray) zip = saltmere('w');
	g_autofree gchar *outside = g_build_filename(fx->t->dir, "outside.jpg", NULL);

	put(in_inbox(fx, "Mixed/tidewater.epub"), tide->data, tide->len);
	put_text(fx, "Mixed/notes.docx", "notes");
	put_text(fx, "Mixed/cover.jpg", "cover");
	put_text(fx, "Mixed/readme.txt", "a short note");
	put_sparse(in_inbox(fx, "Mixed/story.txt"), 65 * 1024);
	put_sparse(in_inbox(fx, "Mixed/poster.jpg"), 21 * 1024 * 1024);
	put_text(fx, "Linked/x", "");
	g_assert_cmpint(g_unlink(in_inbox(fx, "Linked/x")), ==, 0);
	put(outside, (const guint8 *)"outside", 7);
	g_assert_cmpint(symlink(outside, in_inbox(fx, "Mixed/linked.jpg")), ==, 0);
	put(in_inbox(fx, "Packed/orchard.epub"), orchard->data, orchard->len);
	put(in_inbox(fx, "Packed/books.zip"), zip->data, zip->len);
	put_text(fx, "Packed/cover.jpg", "cover");
	settle(fx);
	expect_state(fx, "Mixed/tidewater.epub", "done");
	expect_state(fx, "Packed/orchard.epub", "done");
	/* Only the small file beside the book Axis knows goes. */
	g_assert_false(exists(in_inbox(fx, "Mixed/cover.jpg")));
	g_assert_true(exists(in_recycle(fx, "Mixed/cover.jpg")));
	g_assert_true(exists(in_recycle(fx, "Mixed/readme.txt")));
	g_assert_true(exists(in_inbox(fx, "Mixed/story.txt")));
	g_assert_true(exists(in_inbox(fx, "Mixed/notes.docx")));
	g_assert_true(exists(in_inbox(fx, "Mixed/poster.jpg")));
	g_assert_true(g_file_test(in_inbox(fx, "Mixed/linked.jpg"), G_FILE_TEST_IS_SYMLINK));
	g_assert_true(same_bytes(outside, (const guint8 *)"outside", 7));
	g_assert_true(exists(in_inbox(fx, "Packed/books.zip")));
	g_assert_true(exists(in_inbox(fx, "Packed/cover.jpg")));
	later(fx, 2 * 86400);
	run(fx);
	g_assert_true(exists(in_inbox(fx, "Mixed/notes.docx")));
	g_assert_true(exists(in_inbox(fx, "Packed/cover.jpg")));
	g_assert_true(exists(in_inbox(fx, "Mixed/story.txt")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 2);
	/* An empty folder that never held a book file stays (a mount point
	 * whose disk is away looks the same). */
	g_assert_true(g_file_test(in_inbox(fx, "Linked"), G_FILE_TEST_IS_DIR));
}

/* 5.85: A second copy that changed since it was judged is not removed but
 * read again, and removed once it is judged again; one replaced at its name
 * while being removed is left. */
static void
test_changed_copy_left(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) first = saltmere('x');
	g_autoptr(GByteArray) second = saltmere('y');
	g_autofree gchar *b = inbox_path(fx, "b/saltmere.epub");
	AxisBooksImportFolderSettings settings;
	gint fd;

	cleanup_off(fx);
	put(in_inbox(fx, "a/saltmere.epub"), first->data, first->len);
	put(b, second->data, second->len);
	settle(fx);
	expect_state(fx, "b/saltmere.epub", "duplicate has_file");
	/* Changed, then Clean up after filing on. */
	fd = open(b, O_WRONLY | O_APPEND | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(write(fd, "more", 4), ==, 4);
	close(fd);
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = fx->shelf;
	settings.add_books = TRUE;
	settings.cleanup = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
	run(fx);
	g_assert_true(exists(b));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	{
		g_autofree gchar *state = state_of(fx, "b/saltmere.epub");

		g_assert_cmpstr(state, !=, "duplicate has_file");
	}
	/* Judged again: removed. */
	later(fx, 130);
	settle(fx);
	g_assert_false(exists(b));
	g_assert_true(exists(in_recycle(fx, "b/saltmere.epub")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 1);
}

typedef struct
{
	Fixture     *fx;
	const gchar *stage;
	const gchar *path;
	gboolean     stop;
	gboolean     done;
} RemoveAt;

/* At @stage, once: stop the run there, or replace the file at its name. */
static gboolean
remove_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	RemoveAt *r = data;

	if (r->done || strcmp(stage, r->stage) != 0)
		return TRUE;
	r->done = TRUE;
	if (r->path != NULL) {
		g_autofree gchar *temp = g_strdup_printf("%s.new", r->path);

		put(temp, (const guint8 *)"another file", 12);
		g_assert_cmpint(g_rename(temp, r->path), ==, 0);
	}
	return !r->stop;
}

/* 5.86: A file replaced at its name while it is removed is left, and read
 * again. */
static void
test_replaced_while_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) first = saltmere('z');
	g_autoptr(GByteArray) second = saltmere('A');
	g_autofree gchar *b = inbox_path(fx, "b/saltmere.epub");
	RemoveAt at = { fx, "remove", NULL, FALSE, FALSE };

	at.path = b;
	axis_books_import_folder_test_hook(remove_at, &at);
	put(in_inbox(fx, "a/saltmere.epub"), first->data, first->len);
	put(b, second->data, second->len);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(at.done);
	g_assert_true(same_bytes(b, (const guint8 *)"another file", 12));
	g_assert_false(exists(in_recycle(fx, "b/saltmere.epub")));
	/* Its record of intent is forgotten, and the file is read again. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	expect_q(fx, "settling", "SELECT state FROM book_import_item WHERE path = 'b/saltmere.epub'");
	later(fx, 400);
	run(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_true(same_bytes(b, (const guint8 *)"another file", 12));
}

/* 5.87: A run that stops in the middle of a removal, before the move or
 * after it, loses nothing and moves nothing twice: the next run settles the
 * record by where the file is. */
static void
test_restart_in_cleanup(Fixture *fx, gconstpointer data)
{
	static const gchar *const stages[] = { "remove", "removed" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(stages); i++) {
		g_autoptr(GByteArray) first = saltmere('B');
		g_autoptr(GByteArray) second = saltmere('C');
		g_autofree gchar *a_rel = g_strdup_printf("a%u/saltmere.epub", i);
		g_autofree gchar *b_rel = g_strdup_printf("b%u/saltmere.epub", i);
		g_autofree gchar *b = inbox_path(fx, b_rel);
		g_autofree gchar *recycled = recycled_path(fx, b_rel);
		g_autofree gchar *again = g_strdup_printf("%s.1", recycled);
		RemoveAt at = { fx, stages[i], NULL, TRUE, FALSE };

		if (i > 0) {
			/* (Another book each time: the first one's file is filed.) */
			axis_test_db_exec(fx->t->db, "DELETE FROM book_import_removal");
			axis_test_db_exec(fx->t->db, "DELETE FROM import_recycle");
			axis_test_db_exec(fx->t->db, "DELETE FROM book_event WHERE kind = 'copy_removed'");
		}
		axis_books_import_folder_test_hook(remove_at, &at);
		if (i == 0)
			put(in_inbox(fx, a_rel), first->data, first->len);
		put(b, second->data, second->len);
		settle(fx);
		axis_books_import_folder_test_hook(NULL, NULL);
		g_assert_true(at.done);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'moving'"), ==, 1);
		g_assert_true(exists(b) == (i == 0));
		g_assert_true(exists(recycled) == (i == 1));
		/* The next run, past the time a removal takes. */
		later(fx, 400);
		run(fx);
		g_assert_false(exists(b));
		g_assert_true(same_bytes(recycled, second->data, second->len));
		g_assert_false(exists(again));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_removal"), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'copy_removed'"), ==, 1);
		expect_state(fx, b_rel, "gone second_copy");
		/* And again: nothing more. */
		later(fx, 400);
		run(fx);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'copy_removed'"), ==, 1);
	}
}

/* 5.88: What the clean-up moves into the recycle folder is deleted from
 * there as every recycled file is, by the hourly import.cleanup once
 * import.recycle_retention has passed. */
static void
test_recycled_emptied(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) first = saltmere('D');
	g_autoptr(GByteArray) second = saltmere('E');
	g_autoptr(AxisDownloads) downloads = NULL;
	g_autoptr(AxisProbe) probe = NULL;
	g_autoptr(AxisImport) import = NULL;
	g_autofree gchar *recycled = recycled_path(fx, "b/saltmere.epub");
	g_autofree gchar *cover = recycled_path(fx, "b/cover.jpg");
	AxisImportCleanupReport report;

	put(in_inbox(fx, "a/saltmere.epub"), first->data, first->len);
	put(in_inbox(fx, "b/saltmere.epub"), second->data, second->len);
	put_text(fx, "b/cover.jpg", "cover");
	settle(fx);
	g_assert_true(exists(recycled));
	g_assert_true(exists(cover));
	downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, downloads, probe);
	/* Not yet due: kept. */
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(import, 0, &report, &error));
	g_assert_no_error(error);
	g_assert_true(exists(recycled));
	/* Due: deleted from the recycle folder. */
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now() - interval '1 minute'");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(import, 0, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.removed, ==, 2);
	g_assert_false(exists(recycled));
	g_assert_false(exists(cover));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'removed'"), ==, 2);
	/* The import folder's own list still says what went. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_removal"), ==, 2);
}

/* 5.89: With Clean up after filing off, the best format is still filed,
 * but nothing else moves: the second copy, the cover and the folder stay,
 * a day on too, and a person can still delete the copy. */
static void
test_cleanup_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('F');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *m = inbox_path(fx, "Drop/a saltmere.mobi");
	g_autofree gchar *e = inbox_path(fx, "Drop/b saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	AxisBooksImportDeleted deleted;
	gint64 id;

	cleanup_off(fx);
	expect_q(fx, "f", "SELECT cleanup FROM book_import_folder");
	put(m, mobi->data, mobi->len);
	put(e, epub->data, epub->len);
	put_text(fx, "Drop/cover.jpg", "cover");
	g_assert_cmpint(g_mkdir(in_inbox(fx, "Empty"), 0755), ==, 0);
	settle(fx);
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_state(fx, "Drop/a saltmere.mobi", "duplicate has_file");
	later(fx, 2 * 86400);
	run(fx);
	g_assert_true(same_bytes(m, mobi->data, mobi->len));
	g_assert_true(exists(in_inbox(fx, "Drop/cover.jpg")));
	g_assert_true(g_file_test(in_inbox(fx, "Empty"), G_FILE_TEST_IS_DIR));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE tidy"), ==, 0);
	/* A person's delete moves only that file. */
	id = item_of(fx, "Drop/a saltmere.mobi");
	memset(&deleted, 0, sizeof(deleted));
	g_assert_true(delete_shown(fx, fx->inbox, &id, 1, &deleted, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(deleted.removed, ==, 1);
	axis_books_import_deleted_clear(&deleted);
	run(fx);
	g_assert_false(exists(m));
	g_assert_true(exists(in_recycle(fx, "Drop/a saltmere.mobi")));
	g_assert_true(exists(in_inbox(fx, "Drop/cover.jpg")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'copy_removed'"), ==, 0);
}

/* 5.90: A person's delete: only files that wait, of the folder asked for,
 * as the page showed them; a link is never followed. */
static void
test_delete_refused(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('G');
	g_autofree gchar *junk = g_malloc0(12000);
	g_autofree gchar *outside = g_build_filename(fx->t->dir, "outside.epub", NULL);
	g_autofree gchar *broken = inbox_path(fx, "junk.epub");
	g_autofree gchar *second = NULL;
	AxisBooksImportDeleted deleted;
	gint64 second_id = 0;
	gint64 ids[2];
	gint64 done_id;
	gint64 link_id;
	gint64 junk_id;

	memset(junk, 'x', 12000);
	put(in_inbox(fx, "saltmere.epub"), epub->data, epub->len);
	put(broken, (const guint8 *)junk, 12000);
	put(outside, epub->data, epub->len);
	g_assert_cmpint(symlink(outside, in_inbox(fx, "linked.epub")), ==, 0);
	settle(fx);
	done_id = item_of(fx, "saltmere.epub");
	link_id = item_of(fx, "linked.epub");
	junk_id = item_of(fx, "junk.epub");
	/* A file of another import folder than the one asked for: nothing is
	 * deleted. */
	second = g_build_filename(fx->disk, "inbox2", NULL);
	axis_test_storage_mkdir(second);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "inbox2", AXIS_MEDIA_BOOKS, "Second inbox",
		AXIS_ROOT_MODE_IMPORT, &second_id, &error));
	g_assert_no_error(error);
	memset(&deleted, 0, sizeof(deleted));
	g_assert_false(delete_shown(fx, second_id, &junk_id, 1, &deleted, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	ids[0] = junk_id;
	ids[1] = junk_id;
	g_assert_false(delete_shown(fx, fx->shelf, ids, 1, &deleted, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_true(exists(broken));
	/* A file filed, and a link: they do not wait. */
	g_assert_false(delete_shown(fx, fx->inbox, &done_id, 1, &deleted, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(delete_shown(fx, fx->inbox, &link_id, 1, &deleted, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_true(g_file_test(in_inbox(fx, "linked.epub"), G_FILE_TEST_IS_SYMLINK));
	g_assert_true(same_bytes(outside, epub->data, epub->len));
	/* Changed since the page showed it: left, and read again. */
	{
		gint fd = open(broken, O_WRONLY | O_APPEND | O_CLOEXEC);

		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(write(fd, "x", 1), ==, 1);
		close(fd);
	}
	ids[0] = junk_id;
	ids[1] = link_id;
	memset(&deleted, 0, sizeof(deleted));
	g_assert_true(delete_shown(fx, fx->inbox, ids, 2, &deleted, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(deleted.removed, ==, 0);
	g_assert_cmpuint(deleted.changed, ==, 1);
	g_assert_cmpuint(deleted.not_waiting, ==, 1);
	axis_books_import_deleted_clear(&deleted);
	g_assert_true(exists(broken));
	expect_q(fx, "settling", "SELECT state FROM book_import_item WHERE path = 'junk.epub'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	/* Read-only: refused, nothing moved. */
	settle(fx);
	expect_q(fx, "refused", "SELECT state FROM book_import_item WHERE path = 'junk.epub'");
	junk_id = item_of(fx, "junk.epub");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	g_assert_false(delete_shown(fx, fx->inbox, &junk_id, 1, &deleted, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_true(exists(broken));
}

/* ── Cleaning up after filing: the review's findings ────────────── */

/* 5.91: Delete this file moves only the file the page showed: once the look
 * found another file at its name (the same row, other values), the delete
 * is refused with why and nothing moves, and the row is not read again;
 * as the page shows it then, it is deleted (review S2). */
static void
test_delete_what_was_shown(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = g_malloc0(12000);
	g_autofree gchar *other = g_malloc0(14000);
	g_autofree gchar *junk = inbox_path(fx, "junk.epub");
	AxisBooksImportDeleted deleted;
	AxisImportWatchValues shown;
	gint64 id;

	memset(first, 'x', 12000);
	memset(other, 'y', 14000);
	put(junk, (const guint8 *)first, 12000);
	settle(fx);
	expect_q(fx, "refused", "SELECT state FROM book_import_item WHERE path = 'junk.epub'");
	id = item_of(fx, "junk.epub");
	shown = shown_of(fx, id);
	/* Another file at the name, seen by the looks. */
	g_assert_cmpint(g_unlink(junk), ==, 0);
	put(junk, (const guint8 *)other, 14000);
	settle(fx);
	expect_q(fx, "refused", "SELECT state FROM book_import_item WHERE path = 'junk.epub'");
	g_assert_cmpint(item_of(fx, "junk.epub"), ==, id);
	memset(&deleted, 0, sizeof(deleted));
	g_assert_false(axis_books_import_items_delete(fx->books, fx->inbox, &id, &shown, 1, NULL, "root", &deleted,
		&error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "The file at that name is not the one the page showed any more"));
	g_clear_error(&error);
	g_assert_cmpuint(deleted.changed, ==, 1);
	g_assert_cmpuint(deleted.removed, ==, 0);
	axis_books_import_deleted_clear(&deleted);
	g_assert_true(same_bytes(junk, (const guint8 *)other, 14000));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	expect_q(fx, "refused", "SELECT state FROM book_import_item WHERE path = 'junk.epub'");
	/* As the page shows it now. */
	g_assert_true(delete_shown(fx, fx->inbox, &id, 1, &deleted, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(deleted.removed, ==, 1);
	axis_books_import_deleted_clear(&deleted);
	g_assert_true(same_bytes(in_recycle(fx, "junk.epub"), (const guint8 *)other, 14000));
}

typedef struct
{
	Fixture  *fx;
	gint64    id;	/* at whose "placed" */
	gboolean  done;
} TouchAt;

/* At "placed" of the item, once: Busy/notes.docx written. */
static gboolean
touch_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	TouchAt *t = data;

	if (t->done || strcmp(stage, "placed") != 0 || item_id != t->id)
		return TRUE;
	t->done = TRUE;
	put_text(t->fx, "Busy/notes.docx", "notes");
	return TRUE;
}

/* 5.92: A folder that holds a name a program writes to (rsync's
 * ".name.XXXXXX", qBittorrent's ".!qB"), or anything changed within the
 * settle time, keeps its small files for now, and they go once that is over
 * (review S3). */
static void
test_being_written_holds(Fixture *fx, gconstpointer data)
{
	TouchAt touch;
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('K');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'L');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 'M');

	g_assert_true(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_IMPORT_SETTLE, "30s", &error));
	g_assert_no_error(error);
	put(in_inbox(fx, "Rsync/saltmere.epub"), epub->data, epub->len);
	put_text(fx, "Rsync/cover.jpg", "cover");
	put_text(fx, "Rsync/.tidewater.epub.Xa9k2B", "part of a book");
	put(in_inbox(fx, "Torrent/tidewater.epub"), tide->data, tide->len);
	put_text(fx, "Torrent/cover.jpg", "cover");
	put_text(fx, "Torrent/orchard.epub.!qB", "part of a book");
	put(in_inbox(fx, "Busy/orchard.epub"), orchard->data, orchard->len);
	put_text(fx, "Busy/cover.jpg", "cover");
	/* A look; the next one six seconds on, its clock 25 seconds ahead: the
	 * books and covers 31 seconds old, past the settle time of 30 seconds,
	 * and a file written beside a book as it is filed 25 seconds old. */
	run(fx);
	memset(&touch, 0, sizeof(touch));
	touch.fx = fx;
	touch.id = item_of(fx, "Busy/orchard.epub");
	g_usleep(6 * G_USEC_PER_SEC);
	later(fx, 25);
	axis_books_import_folder_test_hook(touch_at, &touch);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(touch.done);
	expect_state(fx, "Rsync/saltmere.epub", "done");
	expect_state(fx, "Torrent/tidewater.epub", "done");
	expect_state(fx, "Busy/orchard.epub", "done");
	g_assert_true(exists(in_inbox(fx, "Rsync/cover.jpg")));
	g_assert_true(exists(in_inbox(fx, "Torrent/cover.jpg")));
	g_assert_true(exists(in_inbox(fx, "Busy/cover.jpg")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE tidy"), ==, 3);
	/* While the names are written: still kept. */
	later(fx, 130);
	run(fx);
	g_assert_true(exists(in_inbox(fx, "Rsync/cover.jpg")));
	g_assert_true(exists(in_inbox(fx, "Torrent/cover.jpg")));
	g_assert_false(exists(in_inbox(fx, "Busy/cover.jpg")));
	g_assert_true(exists(in_inbox(fx, "Busy/notes.docx")));
	/* Once they are gone: the covers go, and the folders. */
	g_assert_cmpint(g_unlink(in_inbox(fx, "Rsync/.tidewater.epub.Xa9k2B")), ==, 0);
	g_assert_cmpint(g_unlink(in_inbox(fx, "Torrent/orchard.epub.!qB")), ==, 0);
	later(fx, 130);
	run(fx);
	g_assert_true(exists(in_recycle(fx, "Rsync/cover.jpg")));
	g_assert_true(exists(in_recycle(fx, "Torrent/cover.jpg")));
	g_assert_false(exists(in_inbox(fx, "Rsync")));
	g_assert_false(exists(in_inbox(fx, "Torrent")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE tidy"), ==, 0);
}

/* 5.93: The best format is filed across looks (review S4): a MOBI that
 * settled waits while an EPUB beside it still settles, and is a second
 * copy once the EPUB is filed. */
static void
test_best_format_waits_for_settling(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('N');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *filed = shelf_path(fx, FILED);

	put(in_inbox(fx, "Drop/saltmere.mobi"), mobi->data, mobi->len);
	run(fx);
	later(fx, 130);
	put(in_inbox(fx, "Drop/saltmere.epub"), epub->data, epub->len);
	run(fx);
	expect_q(fx, "identifying", "SELECT state FROM book_import_item WHERE path = 'Drop/saltmere.mobi'");
	expect_state(fx, "Drop/saltmere.epub", "settling");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	later(fx, 130);
	run(fx);
	expect_state(fx, "Drop/saltmere.epub", "done");
	expect_state(fx, "Drop/saltmere.mobi", "gone second_copy");
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_q(fx, "epub", "SELECT string_agg(format, ',') FROM book_file");
	g_assert_true(exists(in_recycle(fx, "Drop/saltmere.mobi")));
}

/* 5.94: The best format is filed across stops (review S4): while the EPUB
 * of a drop is not filed (its name is taken in the Books folder), the MOBI
 * beside it waits, runs on too; once the name is free and the EPUB is tried
 * again, the EPUB is filed and the MOBI is a second copy. */
static void
test_best_format_waits_for_stop(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('O');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *filed = shelf_path(fx, FILED);

	put(filed, (const guint8 *)"another file", 12);
	put(in_inbox(fx, "Drop/saltmere.epub"), epub->data, epub->len);
	put(in_inbox(fx, "Drop/saltmere.mobi"), mobi->data, mobi->len);
	settle(fx);
	expect_state(fx, "Drop/saltmere.epub", "waiting name_taken");
	expect_q(fx, "identifying", "SELECT state FROM book_import_item WHERE path = 'Drop/saltmere.mobi'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	later(fx, 600);
	run(fx);
	expect_q(fx, "identifying", "SELECT state FROM book_import_item WHERE path = 'Drop/saltmere.mobi'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	g_assert_true(exists(in_inbox(fx, "Drop/saltmere.mobi")));
	/* The name freed, and Try the import again: the EPUB waited as it was
	 * (part C of the adversarial check, finding 1), so the next run files it,
	 * and the MOBI beside it is its second copy. */
	g_assert_cmpint(g_unlink(filed), ==, 0);
	g_assert_true(axis_books_import_item_retry(fx->books, item_of(fx, "Drop/saltmere.epub"), "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "Drop/saltmere.epub", "done");
	expect_state(fx, "Drop/saltmere.mobi", "gone second_copy");
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_q(fx, "epub", "SELECT string_agg(format, ',') FROM book_file");
}

/* 5.95: A Mac's AppleDouble files ("._saltmere.epub", "._cover.jpg") are
 * small files that go with a book, never book files: they go with the rest
 * (review S6). */
static void
test_apple_double(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('P');

	put(in_inbox(fx, "Mac/saltmere.epub"), epub->data, epub->len);
	put_text(fx, "Mac/._saltmere.epub", "what a Mac keeps of it");
	put_text(fx, "Mac/cover.jpg", "cover");
	put_text(fx, "Mac/._cover.jpg", "what a Mac keeps of it");
	settle(fx);
	expect_state(fx, "Mac/saltmere.epub", "done");
	g_assert_true(exists(in_recycle(fx, "Mac/._saltmere.epub")));
	g_assert_true(exists(in_recycle(fx, "Mac/._cover.jpg")));
	g_assert_true(exists(in_recycle(fx, "Mac/cover.jpg")));
	g_assert_false(exists(in_inbox(fx, "Mac")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);
}

/* 5.96: An empty folder goes when it held a book file the look listed that
 * is gone, a day after it was emptied; one that never held such a file (a
 * mount point whose disk is away) stays (review d). */
static void
test_empty_folders(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'Q');

	g_assert_cmpint(g_mkdir(in_inbox(fx, "Mount"), 0755), ==, 0);
	put(in_inbox(fx, "Taken/tidewater.epub"), tide->data, tide->len);
	run(fx);
	expect_state(fx, "Taken/tidewater.epub", "settling");
	/* A person takes the file away while it settles. */
	g_assert_cmpint(g_unlink(in_inbox(fx, "Taken/tidewater.epub")), ==, 0);
	run(fx);
	expect_state(fx, "Taken/tidewater.epub", "gone");
	g_assert_true(g_file_test(in_inbox(fx, "Taken"), G_FILE_TEST_IS_DIR));
	later(fx, 600);
	run(fx);
	g_assert_true(g_file_test(in_inbox(fx, "Taken"), G_FILE_TEST_IS_DIR));
	/* A day on. */
	later(fx, 86400);
	run(fx);
	g_assert_false(exists(in_inbox(fx, "Taken")));
	g_assert_true(g_file_test(in_inbox(fx, "Mount"), G_FILE_TEST_IS_DIR));
	later(fx, 2 * 86400);
	run(fx);
	g_assert_true(g_file_test(in_inbox(fx, "Mount"), G_FILE_TEST_IS_DIR));
}

/* 5.97: A file that waited for a person and that a person removed by hand:
 * the small files left with it go, and the folder (review f). */
static void
test_waiting_removed_by_hand(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = axis_test_books_epub("Lantern Hours", "Dee Nobody", NULL, NULL, 12000, 'R');

	put(in_inbox(fx, "Unknown/lantern.epub"), epub->data, epub->len);
	put_text(fx, "Unknown/cover.jpg", "cover");
	settle(fx);
	expect_state(fx, "Unknown/lantern.epub", "waiting no_book");
	g_assert_true(exists(in_inbox(fx, "Unknown/cover.jpg")));
	g_assert_cmpint(g_unlink(in_inbox(fx, "Unknown/lantern.epub")), ==, 0);
	run(fx);
	expect_state(fx, "Unknown/lantern.epub", "gone no_book");
	g_assert_true(exists(in_recycle(fx, "Unknown/cover.jpg")));
	g_assert_false(exists(in_inbox(fx, "Unknown")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item WHERE tidy"), ==, 0);
}

typedef struct
{
	Fixture  *fx;
	gchar    *path;	/* what to put at "surveyed" */
	GBytes   *bytes;
	gboolean  done;
} SurveyAt;

/* At "surveyed", once: a book file copied into the folder. */
static gboolean
survey_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	SurveyAt *s = data;
	gsize size = 0;
	gconstpointer bytes = g_bytes_get_data(s->bytes, &size);

	(void)item_id;
	if (s->done || strcmp(stage, "surveyed") != 0)
		return TRUE;
	s->done = TRUE;
	put(s->path, bytes, size);
	return TRUE;
}

/* 5.98: A book file copied in between the folder's survey and the moves of
 * its small files: the folder is listed again right before them, and
 * nothing moves; once that book is filed too, the rest goes (review g). */
static void
test_book_copied_in_meanwhile(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('S');
	g_autoptr(GByteArray) tide = axis_test_books_epub("Tidewater Almanac", "Cy Placeholder", NULL, NULL, 12000, 'T');
	SurveyAt at;

	memset(&at, 0, sizeof(at));
	at.fx = fx;
	at.path = inbox_path(fx, "Drop/tidewater.epub");
	at.bytes = g_bytes_new(tide->data, tide->len);
	put(in_inbox(fx, "Drop/saltmere.epub"), epub->data, epub->len);
	put_text(fx, "Drop/cover.jpg", "cover");
	axis_books_import_folder_test_hook(survey_at, &at);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(at.done);
	expect_state(fx, "Drop/saltmere.epub", "done");
	g_assert_true(exists(in_inbox(fx, "Drop/cover.jpg")));
	g_assert_true(exists(at.path));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	/* That book filed: the rest goes. */
	settle(fx);
	expect_state(fx, "Drop/tidewater.epub", "done");
	g_assert_true(exists(in_recycle(fx, "Drop/cover.jpg")));
	g_assert_false(exists(in_inbox(fx, "Drop")));
	g_free(at.path);
	g_bytes_unref(at.bytes);
}

typedef struct
{
	Fixture                *fx;
	gint64                  id;
	AxisImportWatchValues   shown;
	GThread                *thread;
	gboolean                ok;
	AxisBooksImportDeleted  deleted;
	GError                 *error;
} Race;

static gpointer
race_delete(gpointer data)
{
	Race *r = data;

	r->ok = axis_books_import_items_delete(r->fx->books, r->fx->inbox, &r->id, &r->shown, 1, NULL, "root",
		&r->deleted, &r->error);
	return NULL;
}

/* At "record" of the item, once: a person's delete of the same file, which
 * waits for the row's lock that the clean-up holds. */
static gboolean
race_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Race *r = data;

	if (r->thread != NULL || strcmp(stage, "record") != 0 || item_id != r->id)
		return TRUE;
	r->thread = g_thread_new("delete", race_delete, r);
	g_usleep(500 * 1000);
	return TRUE;
}

/* 5.99: A person's Delete of a second copy while the clean-up removes it:
 * one removal, recorded once; the person's is refused (review a). */
static void
test_delete_while_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) first = saltmere('U');
	g_autoptr(GByteArray) second = saltmere('V');
	Race race;

	memset(&race, 0, sizeof(race));
	race.fx = fx;
	put(in_inbox(fx, "a/saltmere.epub"), first->data, first->len);
	put(in_inbox(fx, "b/saltmere.epub"), second->data, second->len);
	run(fx);
	race.id = item_of(fx, "b/saltmere.epub");
	race.shown = shown_of(fx, race.id);
	later(fx, 130);
	axis_books_import_folder_test_hook(race_at, &race);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_nonnull(race.thread);
	g_thread_join(race.thread);
	g_assert_false(race.ok);
	g_assert_error(race.error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&race.error);
	g_assert_cmpuint(race.deleted.removed, ==, 0);
	axis_books_import_deleted_clear(&race.deleted);
	expect_state(fx, "b/saltmere.epub", "gone second_copy");
	g_assert_true(same_bytes(in_recycle(fx, "b/saltmere.epub"), second->data, second->len));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_removal"), ==, 1);
	expect_q(fx, "second_copy kept", "SELECT m.kind || ' ' || c.state FROM book_import_removal m"
		" JOIN import_recycle c ON c.id = m.recycle_id");
}

typedef struct
{
	Fixture *fx;
	gint64   first;	/* at whose "remove" */
	gint64   other;	/* the item chosen */
	gboolean done;
} ChooseDuringRemoval;

static gboolean
choose_during_removal_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	ChooseDuringRemoval *c = data;
	g_autoptr(GError) error = NULL;
	gint64 title;

	if (c->done || strcmp(stage, "remove") != 0 || item_id != c->first)
		return TRUE;
	c->done = TRUE;
	title = n(c->fx, "SELECT title_id FROM book");
	g_assert_true(axis_books_import_item_choose(c->fx->books, c->other, title, "root", &error));
	g_assert_no_error(error);
	return TRUE;
}

/* 5.100: A person's Choose of a second copy made while the clean-up removes
 * another one is kept: the row changed, not the file, so it is left as the
 * person set it, and it is judged by the person's choice on the next run
 * (review b). */
static void
test_choose_kept_during_cleanup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) first = saltmere('W');
	g_autoptr(GByteArray) one = saltmere('X');
	g_autoptr(GByteArray) two = saltmere('Y');
	ChooseDuringRemoval at;

	memset(&at, 0, sizeof(at));
	at.fx = fx;
	put(in_inbox(fx, "a/saltmere.epub"), first->data, first->len);
	put(in_inbox(fx, "b1/saltmere.epub"), one->data, one->len);
	put(in_inbox(fx, "b2/saltmere.epub"), two->data, two->len);
	run(fx);
	at.first = item_of(fx, "b1/saltmere.epub");
	at.other = item_of(fx, "b2/saltmere.epub");
	axis_books_import_folder_test_hook(choose_during_removal_at, &at);
	later(fx, 130);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(at.done);
	expect_state(fx, "b1/saltmere.epub", "gone second_copy");
	/* The choice stands: not read again, its book kept. */
	expect_q(fx, "identifying true", "SELECT state || ' ' || (book_id IS NOT NULL) FROM book_import_item"
		" WHERE path = 'b2/saltmere.epub'");
	g_assert_true(exists(in_inbox(fx, "b2/saltmere.epub")));
	/* The next run: judged by it, a second copy, removed. */
	run(fx);
	expect_state(fx, "b2/saltmere.epub", "gone second_copy");
	g_assert_true(exists(in_recycle(fx, "b2/saltmere.epub")));
}

/* At "removed" of the item, once: the removal's own row deleted, as if its
 * import folder had gone meanwhile. */
static gboolean
drop_removal_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	RemoveAt *r = data;
	g_autofree gchar *sql = NULL;

	if (r->done || strcmp(stage, "removed") != 0 || item_id <= 0)
		return TRUE;
	r->done = TRUE;
	sql = g_strdup_printf("DELETE FROM book_import_removal WHERE item_id = %" G_GINT64_FORMAT, item_id);
	axis_test_db_exec(r->fx->t->db, sql);
	return TRUE;
}

/* 5.101: While a removal of an import folder's file is under way, the
 * folder is not removed and keeps its kind; a file with another name
 * elsewhere (a download client's hardlink) found in the recycle folder
 * after a stop is recorded there, and deleted from there by import.cleanup,
 * its other name kept; a removal whose own row went meanwhile is recorded
 * in the recycle folder all the same (review c). */
static void
test_removal_records_kept(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) first = saltmere('Z');
	g_autoptr(GByteArray) second = saltmere('0');
	g_autoptr(GByteArray) third = saltmere('1');
	g_autoptr(GByteArray) fourth = saltmere('2');
	g_autoptr(AxisDownloads) downloads = NULL;
	g_autoptr(AxisProbe) probe = NULL;
	g_autoptr(AxisImport) import = NULL;
	g_autofree gchar *client = g_build_filename(fx->t->dir, "client copy.epub", NULL);
	AxisImportCleanupReport report;
	RemoveAt at = { fx, "remove", NULL, TRUE, FALSE };
	RemoveAt stop = { fx, "removed", NULL, TRUE, FALSE };
	RemoveAt drop = { fx, "removed", NULL, FALSE, FALSE };

	/* 1. Stopped with its move recorded and not made: the folder stays, and
	 * keeps its kind, until the next run settles it. */
	put(in_inbox(fx, "a/saltmere.epub"), first->data, first->len);
	put(in_inbox(fx, "b/saltmere.epub"), second->data, second->len);
	axis_books_import_folder_test_hook(remove_at, &at);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(at.done);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'moving'"), ==, 1);
	g_assert_false(axis_storage_remove_root(fx->t->storage, fx->inbox, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "Axis is moving 1 file of this folder to the recycle folder"));
	g_clear_error(&error);
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->inbox, AXIS_ROOT_MODE_KEEP, &error));
	g_assert_nonnull(strstr(error->message, "to the recycle folder of its disk"));
	g_clear_error(&error);
	later(fx, 400);
	run(fx);
	expect_state(fx, "b/saltmere.epub", "gone second_copy");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 1);

	/* 2. A file with another name elsewhere, stopped after its move. */
	put(in_inbox(fx, "c/saltmere.epub"), third->data, third->len);
	g_assert_cmpint(link(in_inbox(fx, "c/saltmere.epub"), client), ==, 0);
	axis_books_import_folder_test_hook(remove_at, &stop);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(stop.done);
	g_assert_true(exists(in_recycle(fx, "c/saltmere.epub")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'moving'"), ==, 1);
	later(fx, 400);
	run(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'moving'"), ==, 0);
	expect_q(fx, "kept", "SELECT state FROM import_recycle WHERE original_path = 'inbox/c/saltmere.epub'");
	expect_state(fx, "c/saltmere.epub", "gone second_copy");

	/* 3. Its own row gone between the move and its record. */
	put(in_inbox(fx, "d/saltmere.epub"), fourth->data, fourth->len);
	axis_books_import_folder_test_hook(drop_removal_at, &drop);
	settle(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(drop.done);
	g_assert_true(exists(in_recycle(fx, "d/saltmere.epub")));
	expect_q(fx, "kept", "SELECT state FROM import_recycle WHERE original_path = 'inbox/d/saltmere.epub'");

	/* Each deleted from the recycle folder once due; the other name of the
	 * linked one is kept. */
	downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, downloads, probe);
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now() - interval '1 minute'");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(import, 0, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.removed, ==, 3);
	g_assert_false(exists(in_recycle(fx, "b/saltmere.epub")));
	g_assert_false(exists(in_recycle(fx, "c/saltmere.epub")));
	g_assert_false(exists(in_recycle(fx, "d/saltmere.epub")));
	g_assert_true(same_bytes(client, third->data, third->len));
}

/* 5.102: A second copy judged before the clean-up was turned on (or before
 * it was built) is identified again before its file is moved: nothing is
 * moved on the run that turns it on; the next run judges it again, and
 * removes it (review e). */
static void
test_old_copy_judged_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) first = saltmere('3');
	g_autoptr(GByteArray) second = saltmere('4');
	AxisBooksImportFolderSettings settings;

	cleanup_off(fx);
	put(in_inbox(fx, "a/saltmere.epub"), first->data, first->len);
	put(in_inbox(fx, "b/saltmere.epub"), second->data, second->len);
	settle(fx);
	expect_state(fx, "b/saltmere.epub", "duplicate has_file");
	expect_q(fx, "f", "SELECT copy_judged FROM book_import_item WHERE path = 'b/saltmere.epub'");
	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = fx->shelf;
	settings.add_books = TRUE;
	settings.cleanup = TRUE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_q(fx, "identifying", "SELECT state || coalesce(' ' || book_id, '') FROM book_import_item"
		" WHERE path = 'b/saltmere.epub'");
	g_assert_true(exists(in_inbox(fx, "b/saltmere.epub")));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	run(fx);
	expect_state(fx, "b/saltmere.epub", "gone second_copy");
	g_assert_true(same_bytes(in_recycle(fx, "b/saltmere.epub"), second->data, second->len));
}

/* ── Force import ───────────────────────────────────────────────── */

/* The MOBI's place in a Books folder. */
#define FILED_MOBI "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.mobi"

/* How the old file and the new one of a Force import lie to each other. */
typedef enum
{
	FORCE_OTHER_NAME,	/* a MOBI and an EPUB in one folder of one disk */
	FORCE_OTHER_DISK,	/* the MOBI on the import folder's disk, the EPUB to another one */
	FORCE_SAME_NAME,	/* two EPUBs of one name on one disk */
	FORCE_SAME_NAME_COPY,	/* the same, on another disk than the import folder's */
	FORCE_SAME_BYTES_COPY	/* and the two files the same, byte for byte */
} ForceHow;

/* A book that has a file, and a second copy of it that waits. */
typedef struct
{
	Fixture    *fx;
	ForceHow    how;
	GByteArray *old;
	GByteArray *new;
	gchar      *old_path;	/* the book's file */
	gchar      *old_recycled;	/* where it goes */
	gchar      *new_path;	/* where the new one goes */
	gchar      *dropped;	/* where it waits */
	gchar      *folder;	/* the book's folder that the new one goes into */
	gint64      item;
	gint64      old_shelf;	/* the Books folder of each */
	gint64      new_shelf;
	const gchar *stop;	/* the stage to stop at, or NULL */
	guint       stopped;
	guint       stages;
} Forced;

static void
forced_clear(Forced *f)
{
	g_clear_pointer(&f->old, g_byte_array_unref);
	g_clear_pointer(&f->new, g_byte_array_unref);
	g_clear_pointer(&f->old_path, g_free);
	g_clear_pointer(&f->old_recycled, g_free);
	g_clear_pointer(&f->new_path, g_free);
	g_clear_pointer(&f->dropped, g_free);
	g_clear_pointer(&f->folder, g_free);
}

/* (Set one to zeros where it is declared: a case that is skipped before
 * force_setup() clears it all the same.) */
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Forced, forced_clear)

/* The import folder's destination, and its Clean up after filing off. */
static void
files_into(
	Fixture *fx,
	gint64   root_id
){
	g_autoptr(GError) error = NULL;
	AxisBooksImportFolderSettings settings;

	memset(&settings, 0, sizeof(settings));
	settings.dest_root_id = root_id;
	settings.add_books = TRUE;
	settings.cleanup = FALSE;
	g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
	g_assert_no_error(error);
}

static gboolean
forced_same_name(const Forced *f)
{
	return f->how == FORCE_SAME_NAME || f->how == FORCE_SAME_NAME_COPY || f->how == FORCE_SAME_BYTES_COPY;
}

/* The book's file filed, and the second copy waiting. */
static void
force_drop(Forced *f)
{
	Fixture *fx = f->fx;
	g_autofree gchar *old_drop = inbox_path(fx, forced_same_name(f) ? "Old/saltmere.epub" : "Old/saltmere.mobi");

	files_into(fx, f->old_shelf);
	put(old_drop, f->old->data, f->old->len);
	settle(fx);
	g_assert_true(same_bytes(f->old_path, f->old->data, f->old->len));
	files_into(fx, f->new_shelf);
	put(f->dropped, f->new->data, f->new->len);
	later(fx, 60);
	settle(fx);
	expect_state(fx, "New/saltmere.epub", forced_same_name(f) ? "duplicate has_file" : "duplicate better_format");
	f->item = item_of(fx, "New/saltmere.epub");
	f->stopped = 0;
	f->stages = 0;
	f->stop = NULL;
}

static void
force_setup(
	Fixture  *fx,
	ForceHow  how,
	Forced   *f
){
	g_autofree gchar *disk2 = NULL;
	const gchar *old_disk = fx->disk;
	const gchar *new_disk = fx->disk;
	const gchar *old_shelf = SHELF;
	const gchar *new_shelf = SHELF;
	const gchar *old_rel;

	memset(f, 0, sizeof(*f));
	f->fx = fx;
	f->how = how;
	old_rel = forced_same_name(f) ? FILED : FILED_MOBI;
	f->old = forced_same_name(f) ? saltmere('O') : saltmere_mobi();
	f->new = saltmere(how == FORCE_SAME_BYTES_COPY ? 'O' : 'N');
	f->old_shelf = f->new_shelf = fx->shelf;
	if (how == FORCE_OTHER_DISK || how == FORCE_SAME_NAME_COPY || how == FORCE_SAME_BYTES_COPY) {
		gint64 volume2;

		disk2 = axis_test_library_disk(fx->t, "disk2");
		volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
		f->new_shelf = axis_test_library_add_root(fx->t, volume2, disk2, "shelf", AXIS_MEDIA_BOOKS);
		new_disk = disk2;
		new_shelf = "shelf";
		if (how != FORCE_OTHER_DISK) {
			f->old_shelf = f->new_shelf;
			old_disk = disk2;
			old_shelf = "shelf";
		}
	}
	f->old_path = g_build_filename(old_disk, old_shelf, old_rel, NULL);
	f->old_recycled = g_build_filename(old_disk, AXIS_VOLUME_RECYCLE_DIR, old_shelf, old_rel, NULL);
	f->new_path = g_build_filename(new_disk, new_shelf, FILED, NULL);
	f->folder = g_path_get_dirname(f->new_path);
	f->dropped = inbox_path(fx, "New/saltmere.epub");
	force_drop(f);
}

/* Everything that the last import left taken away, on the disks and in the
 * database, for the next one of a test that makes several. */
static void
force_again(Forced *f)
{
	const gchar *const paths[] = { f->old_path, f->old_recycled, f->new_path, f->dropped };
	guint i;

	axis_test_db_exec(f->fx->t->db, "DELETE FROM book_import_item");
	axis_test_db_exec(f->fx->t->db, "DELETE FROM import_recycle");
	axis_test_db_exec(f->fx->t->db, "DELETE FROM import");
	axis_test_db_exec(f->fx->t->db, "DELETE FROM library_file");
	axis_test_db_exec(f->fx->t->db, "DELETE FROM book");
	axis_test_db_exec(f->fx->t->db, "DELETE FROM book_event");
	for (i = 0; i < G_N_ELEMENTS(paths); i++)
		(void)g_unlink(paths[i]);
	g_byte_array_unref(f->old);
	f->old = forced_same_name(f) ? saltmere('O') : saltmere_mobi();
	force_drop(f);
}

/* A person's Force import of @item as the page @page shows it (looked at
 * now when %NULL). */
static gboolean
force_as(
	Fixture               *fx,
	gint64                 item,
	AxisBooksImportForce  *page,
	GError               **error
){
	g_autoptr(AxisBooksImportForce) now = NULL;
	AxisBooksImportOldShown olds[4];
	guint i;

	if (page == NULL) {
		if (!axis_books_import_item_force_review(fx->books, item, &now, error))
			return FALSE;
		page = now;
	}
	g_assert_cmpuint(page->olds->len, <=, G_N_ELEMENTS(olds));
	for (i = 0; i < page->olds->len; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(page->olds, i);

		olds[i].file_id = old->file_id;
		olds[i].ino = old->ino;
		olds[i].size = old->size;
		olds[i].mtime_ns = old->mtime_ns;
		olds[i].ctime_ns = old->ctime_ns;
	}
	return axis_books_import_item_force(fx->books, item, &page->values, page->dest_root_id, olds, page->olds->len, "root",
		error);
}

static void
force_now(Forced *f)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(force_as(f->fx, f->item, NULL, &error));
	g_assert_no_error(error);
}

/* The two sides of the promise, at every moment: the old file whole at its
 * place, or the new one whole at its own, and the book with a file in the
 * library; and nothing searched for. */
static void
force_holds(Forced *f)
{
	gboolean old = same_bytes(f->old_path, f->old->data, f->old->len);
	gboolean new = same_bytes(f->new_path, f->new->data, f->new->len);

	g_assert_true(old || new);
	g_assert_cmpint(n(f->fx, "SELECT count(*) FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.state = 'present'"), >=, 1);
	g_assert_cmpint(n(f->fx, "SELECT count(*) FROM job WHERE kind LIKE 'books.search%'"), ==, 0);
	g_assert_cmpint(n(f->fx, "SELECT count(*) FROM book WHERE NOT monitored"), ==, 0);
}

static gboolean
force_hook(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	Forced *f = data;

	if (item_id != f->item)
		return TRUE;
	f->stages++;
	force_holds(f);
	if (f->stop != NULL && strcmp(stage, f->stop) == 0) {
		f->stopped++;
		return FALSE;
	}
	return TRUE;
}

/* The end of a Force import: the new file is the book's one file, the old
 * one whole in the recycle folder of its disk with no other name, recorded
 * for two days, and nothing is left over. */
static void
force_done_well(Forced *f)
{
	Fixture *fx = f->fx;
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *dropped_dir = g_path_get_dirname(f->dropped);
	struct stat st;

	force_holds(f);
	expect_state(fx, "New/saltmere.epub", "done");
	g_assert_true(same_bytes(f->new_path, f->new->data, f->new->len));
	g_assert_true(same_bytes(f->old_recycled, f->old->data, f->old->len));
	g_assert_cmpint(g_lstat(f->old_recycled, &st), ==, 0);
	g_assert_cmpuint((guint)st.st_nlink, ==, 1);
	if (strcmp(f->old_path, f->new_path) != 0)
		g_assert_false(exists(f->old_path));
	g_assert_false(exists(f->dropped));
	g_assert_cmpuint(entries_of(f->folder), ==, 1);
	g_assert_cmpuint(entries_of(work), ==, 0);
	expect_q(fx, "epub import_folder 1", "SELECT string_agg(f.format || ' ' || f.came, ',') || ' ' || count(*)"
		" FROM book_file f JOIN library_file lf ON lf.id = f.file_id WHERE lf.state = 'present'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file lf JOIN book_file f ON f.file_id = lf.id"
		" JOIN book_import_item i ON i.book_file_id = f.id WHERE f.sha256 = i.sha256 AND lf.size = i.size_bytes"
		" AND i.path = 'New/saltmere.epub'"), ==, 1);
	expect_q(fx, "recycled root 1", "SELECT string_agg(state || ' ' || by_user, ',') || ' ' || count(*)"
		" FROM book_import_replace");
	/* Recorded in the recycle folder, for two days, and listed with the
	 * book's name for a person who puts it back. */
	expect_q(fx, "The Saltmere Ledger by Ann Example root t", "SELECT label || ' ' || by_user || ' ' ||"
		" CASE WHEN remove_after BETWEEN now() + interval '47 hours' AND now() + interval '49 hours' THEN 't'"
		" ELSE 'f' END FROM import_recycle WHERE state = 'kept'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
	/* The history: what was replaced by what, from where and by whom. */
	expect_q(fx, "root 1", "SELECT max(by_user) || ' ' || count(*) FROM book_event WHERE kind = 'upgraded'");
	expect_in(fx, "Filed from the import folder Book inbox (New/saltmere.epub) into ",
		"SELECT text FROM book_event WHERE kind = 'upgraded'");
	expect_in(fx, ", in place of Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.",
		"SELECT text FROM book_event WHERE kind = 'upgraded'");
	expect_in(fx, "): root chose Force import on the Import folder page.",
		"SELECT text FROM book_event WHERE kind = 'upgraded'");
	expect_q(fx, "root 1", "SELECT max(by_user) || ' ' || count(*) FROM book_event WHERE kind = 'copy_removed'");
	expect_in(fx, ", was replaced by " FILED ", as root chose with Force import on the Import folder page: Axis moved it "
		"to the recycle folder of its disk (.axis-recycle/", "SELECT text FROM book_event WHERE kind = 'copy_removed'");
}

/* Nothing was replaced: both files where they were, whole, the second copy
 * waiting with @why, and no word, no row and no name left over. */
static void
force_undone(
	Forced      *f,
	const gchar *why
){
	Fixture *fx = f->fx;
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *old_dir = g_path_get_dirname(f->old_path);

	expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
	expect_in(fx, "Axis did not force the import of this file, and the book keeps its file. ", "SELECT reason_text"
		" FROM book_import_item WHERE path = 'New/saltmere.epub' ORDER BY id DESC LIMIT 1");
	expect_in(fx, why, "SELECT reason_text FROM book_import_item WHERE path = 'New/saltmere.epub' ORDER BY id DESC"
		" LIMIT 1");
	g_assert_true(same_bytes(f->dropped, f->new->data, f->new->len));
	g_assert_cmpuint(entries_of(old_dir), ==, 1);
	g_assert_cmpuint(entries_of(work), ==, 0);
	g_assert_false(exists(f->old_recycled));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind IN ('upgraded', 'copy_removed')"), ==, 0);
}

/* The four ways a Force import goes: before the word nothing moves, and
 * after it the next run files the new file, then recycles the old one; the
 * promise holds at each stage, and the run after it changes nothing. */
static void
test_force_replaces(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(AxisBooksImportForce) page = NULL;
	g_autoptr(GError) error = NULL;
	ForceHow how = GPOINTER_TO_INT(data);
	gboolean same_name;
	const AxisBooksImportOld *old;

	force_setup(fx, how, &f);
	same_name = forced_same_name(&f);
	/* A week on, it still waits: Axis replaces nothing by itself. */
	later(fx, 7 * 86400);
	run(fx);
	expect_state(fx, "New/saltmere.epub", same_name ? "duplicate has_file" : "duplicate better_format");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	/* What the page says. */
	g_assert_true(axis_books_import_item_force_review(fx->books, f.item, &page, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(page->dest_path, ==, FILED);
	g_assert_null(page->worse);
	g_assert_cmpuint(page->olds->len, ==, 1);
	old = g_ptr_array_index(page->olds, 0);
	g_assert_cmpstr(old->rel_path, ==, same_name ? FILED : FILED_MOBI);
	g_assert_cmpint(old->format, ==, same_name ? AXIS_BOOK_FORMAT_EPUB : AXIS_BOOK_FORMAT_MOBI);
	g_assert_cmpuint(old->size, ==, f.old->len);
	/* The word: nothing moves yet, and it waits for a person no more. */
	g_assert_true(force_as(fx, f.item, page, &error));
	g_assert_no_error(error);
	expect_state(fx, "New/saltmere.epub", "identifying");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_true(exists(f.dropped));
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 0);
	}
	axis_books_import_folder_test_hook(force_hook, &f);
	run(fx);
	g_assert_cmpuint(f.stages, >=, 9);
	force_done_well(&f);
	run(fx);
	later(fx, 3600);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	force_done_well(&f);
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 0);
	}
	/* Asked for again: it waits no more. */
	g_assert_false(force_as(fx, f.item, page, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
}

/* The old file edited in place: the same inode and size. */
static void
edit_old(Forced *f)
{
	gint fd = open(f->old_path, O_WRONLY | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pwrite(fd, "Z", 1, 3000), ==, 1);
	close(fd);
	f->old->data[3000] = 'Z';
}

/* The stages that a Force import goes through, by how the two files lie. */
static const gchar *const force_stages[][11] = {	/* by ForceHow */
	{ "identified", "claim", "claimed", "place", "placed", "recorded", "retire", "retiring", "retired", NULL },
	{ "identified", "claim", "claimed", "place", "copy", "placed", "recorded", "retire", "retiring", "retired", NULL },
	{ "identified", "claim", "claimed", "place", "replace", "linked", "staged", "swapped", "placed", "recorded", NULL },
	{ "identified", "claim", "claimed", "place", "copy", "replace", "linked", "swapped", "placed", "recorded", NULL },
	{ "claimed", "copy", "replace", "linked", "swapped", "placed", "recorded", NULL },
};

/* The run stopped at each stage as if the daemon died there: the book has
 * its old file or its new one, whole and in the library, and the next run
 * finishes the import, once. */
static void
test_force_stop(Fixture *fx, gconstpointer data)
{
	const gchar *const *stage;
	g_auto(Forced) f = { 0 };

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	for (stage = force_stages[GPOINTER_TO_INT(data)]; *stage != NULL; stage++) {
		if (stage != force_stages[GPOINTER_TO_INT(data)])
			force_again(&f);
		g_test_message("stopped at %s", *stage);
		force_now(&f);
		f.stop = *stage;
		axis_books_import_folder_test_hook(force_hook, &f);
		run(fx);
		if (f.stopped != 1)
			g_error("the stage %s was met %u times", *stage, f.stopped);
		force_holds(&f);
		f.stop = NULL;
		later(fx, 1);
		run(fx);
		force_done_well(&f);
		run(fx);
		axis_books_import_folder_test_hook(NULL, NULL);
		force_done_well(&f);
	}
}

/* The ones at which the book's file is still the old one. */
static const gchar *const force_before[][8] = {
	{ "claimed", NULL },
	{ "claimed", "copy", NULL },
	{ "claim", "claimed", "replace", "linked", "staged", NULL },
	{ "claimed", "copy", "replace", "linked", NULL },
};

/* A stop before the new file is in its place, and the book's file changed
 * before the next run: the word does not outlive that.  What was begun is
 * undone, the new file is back in the import folder, and the book keeps its
 * file, as it is now. */
static void
test_force_stop_changed(Fixture *fx, gconstpointer data)
{
	const gchar *const *stage;
	g_auto(Forced) f = { 0 };

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	for (stage = force_before[GPOINTER_TO_INT(data)]; *stage != NULL; stage++) {
		if (stage != force_before[GPOINTER_TO_INT(data)])
			force_again(&f);
		g_test_message("stopped at %s", *stage);
		force_now(&f);
		f.stop = *stage;
		axis_books_import_folder_test_hook(force_hook, &f);
		run(fx);
		axis_books_import_folder_test_hook(NULL, NULL);
		g_assert_cmpuint(f.stopped, ==, 1);
		/* Edited in place: the same inode and size, another time and bytes. */
		edit_old(&f);
		run(fx);
		force_undone(&f, "is not the one the page showed any more: it changed, or another file has its name now.");
		g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
		/* The word is over: nothing happens on a later run. */
		later(fx, 3600);
		run(fx);
		force_undone(&f, "is not the one the page showed any more");
	}
	/* The page can be asked again, for the file as it is now. */
	force_now(&f);
	run(fx);
	force_done_well(&f);
}

/* What is not what the page showed is refused, with nothing moved: the
 * book's file changed, replaced or joined by another, the file of the import
 * folder changed, the folder it is filed into changed. */
static void
test_force_outdated(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(AxisBooksImportForce) page = NULL;
	g_autoptr(AxisBooksImportForce) again = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *other = NULL;
	struct timespec times[2];
	gint64 shelf2;

	force_setup(fx, FORCE_OTHER_NAME, &f);
	g_assert_true(axis_books_import_item_force_review(fx->books, f.item, &page, &error));
	g_assert_no_error(error);
	/* The book's file touched: its times say so. */
	memset(times, 0, sizeof(times));
	times[0].tv_nsec = UTIME_OMIT;
	times[1].tv_sec = 1700000000;
	g_assert_cmpint(utimensat(AT_FDCWD, f.old_path, times, 0), ==, 0);
	g_assert_false(force_as(fx, f.item, page, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "The page is out of date: the file, a file of its book or the folder it is "
		"filed into is not what the page showed any more. Axis moved nothing."));
	g_clear_error(&error);
	expect_state(fx, "New/saltmere.epub", "duplicate better_format");
	/* Another folder to file into. */
	g_assert_true(axis_books_import_item_force_review(fx->books, f.item, &again, &error));
	disk2 = axis_test_library_disk(fx->t, "disk2");
	shelf2 = axis_test_library_add_root(fx->t, axis_test_library_add_volume_beside(fx->t, disk2, "Disk two"), disk2,
		"shelf", AXIS_MEDIA_BOOKS);
	files_into(fx, shelf2);
	g_assert_false(force_as(fx, f.item, again, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	files_into(fx, fx->shelf);
	/* Another file at the book's file's name: not even the page opens. */
	other = g_strdup_printf("%s.new", f.old_path);
	put(other, f.old->data, f.old->len);
	g_assert_cmpint(g_rename(other, f.old_path), ==, 0);
	g_assert_false(force_as(fx, f.item, again, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "is not on its disk as the library records it (it changed, or it is gone), "
		"so nothing is replaced: scan the library, then look again."));
	g_clear_error(&error);
	/* The file of the import folder changed. */
	put(f.dropped, f.old->data, f.old->len);
	g_assert_false(force_as(fx, f.item, again, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "The file is not the one that Axis read any more"));
	g_clear_error(&error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	/* No such file waits, and a file that waits for something else. */
	g_assert_false(force_as(fx, f.item + 1000, NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "settling");
	g_assert_false(force_as(fx, f.item, NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "does not wait as a second copy of a book any more"));
}

/* The word ends with a change of either file before the run, with a dismiss,
 * and with a disk that cannot be written to; what waits again waits for a
 * person, and nothing is replaced later by itself. */
static void
test_force_word_ends(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GError) error = NULL;
	struct timespec times[2];

	force_setup(fx, FORCE_SAME_NAME, &f);
	memset(times, 0, sizeof(times));
	times[0].tv_nsec = UTIME_OMIT;
	times[1].tv_sec = 1700000000;

	/* The book's file changed. */
	force_now(&f);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace WHERE state = 'asked'"), ==, 1);
	g_assert_cmpint(utimensat(AT_FDCWD, f.old_path, times, 0), ==, 0);
	run(fx);
	force_undone(&f, "is not the one the page showed any more: it changed, or another file has its name now.");
	{
		g_autoptr(GPtrArray) items = notices(fx);
		const AxisAttentionItem *notice = notice_of(items, "books.import_folder", f.item);

		g_assert_nonnull(notice);
		g_assert_nonnull(strstr(notice->tail, "Axis could not file it in place of its book's file, as you asked, and the "
			"page says why"));
	}
	/* The clean-up never takes it for a second copy to remove, though the
	 * setting is on now. */
	{
		AxisBooksImportFolderSettings settings;

		memset(&settings, 0, sizeof(settings));
		settings.dest_root_id = fx->shelf;
		settings.add_books = TRUE;
		settings.cleanup = TRUE;
		g_assert_true(axis_books_import_folder_set(fx->books, fx->inbox, &settings, "root", &error));
		g_assert_no_error(error);
	}
	later(fx, 86400);
	run(fx);
	force_undone(&f, "is not the one the page showed any more");

	/* Dismissed. */
	force_now(&f);
	g_assert_true(axis_books_import_item_dismiss(fx->books, f.item, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "dismissed");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_true(same_bytes(f.dropped, f.new->data, f.new->len));
	files_into(fx, fx->shelf);

	/* The new file changed: read again, and judged as any other. */
	g_assert_cmpint(g_unlink(f.dropped), ==, 0);
	later(fx, 60);
	run(fx);
	put(f.dropped, f.new->data, f.new->len);
	settle(fx);
	expect_state(fx, "New/saltmere.epub", "duplicate has_file");
	f.item = item_of(fx, "New/saltmere.epub");
	force_now(&f);
	g_assert_cmpint(utimensat(AT_FDCWD, f.dropped, times, 0), ==, 0);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "settling");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);
	later(fx, 130);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "duplicate has_file");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));

	/* The disks read-only: refused at once; and after the word, it is over,
	 * and nothing is replaced once they are writable again. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_false(force_as(fx, f.item, NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "so nothing is replaced: "));
	g_clear_error(&error);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	force_now(&f);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	run(fx);
	force_undone(&f, "Axis cannot write to the disks now: ");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	run(fx);
	later(fx, 3600);
	run(fx);
	force_undone(&f, "Axis cannot write to the disks now: ");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
}

typedef struct
{
	Forced      *f;
	const gchar *stage;
	void       (*act)(Forced *f);
	gboolean     done;
} ActAt;

static gboolean
act_at(
	const gchar *stage,
	gint64       item_id,
	gpointer     data
){
	ActAt *a = data;

	if (!a->done && item_id == a->f->item && strcmp(stage, a->stage) == 0) {
		a->done = TRUE;
		a->act(a->f);
	}
	return TRUE;
}

static void
read_only_on(Forced *f)
{
	g_assert_true(axis_settings_set(f->fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", NULL));
}

static void
unlink_recycled(Forced *f)
{
	g_assert_cmpint(g_unlink(f->old_recycled), ==, 0);
}

/* Once the new file is filed, an old one that cannot go now goes later: a
 * disk made read-only keeps it, the page's row says so, the row of the item
 * stays past its time for it, and the next run that can moves it. */
static void
test_force_old_later(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GError) error = NULL;
	ActAt act;

	force_setup(fx, FORCE_OTHER_NAME, &f);
	force_now(&f);
	memset(&act, 0, sizeof(act));
	act.f = &f;
	act.stage = "recorded";
	act.act = read_only_on;
	axis_books_import_folder_test_hook(act_at, &act);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(act.done);
	expect_state(fx, "New/saltmere.epub", "done");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	expect_q(fx, "asked t", "SELECT state || ' ' || CASE WHEN note IS NOT NULL THEN 't' ELSE 'f' END"
		" FROM book_import_replace");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	/* Its row is kept for that, long after a done row's time. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET finished_at = now() - interval '30 days'"
		" WHERE state = 'done'");
	run(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace WHERE state = 'asked'"), ==, 1);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET finished_at = now() WHERE state = 'done'");
	run(fx);
	force_done_well(&f);
}

/* An old file that changed after the new one was filed stays, and so does
 * one whose new file was taken away again: the row and the history say why,
 * once. */
static void
test_force_old_left(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	gboolean new_gone = GPOINTER_TO_INT(data) != 0;
	ActAt act;

	force_setup(fx, FORCE_OTHER_NAME, &f);
	force_now(&f);
	if (new_gone) {
		f.stop = "recorded";
		axis_books_import_folder_test_hook(force_hook, &f);
		run(fx);
		axis_books_import_folder_test_hook(NULL, NULL);
		g_assert_cmpuint(f.stopped, ==, 1);
		g_assert_cmpint(g_unlink(f.new_path), ==, 0);
	} else {
		memset(&act, 0, sizeof(act));
		act.f = &f;
		act.stage = "recorded";
		act.act = edit_old;
		axis_books_import_folder_test_hook(act_at, &act);
	}
	run(fx);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	expect_state(fx, "New/saltmere.epub", "done");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	expect_q(fx, "left", "SELECT state FROM book_import_replace");
	expect_in(fx, new_gone ? "The file that was filed in its place is not on its disk any more, so this one stays." :
		"It is not the file that the page showed any more", "SELECT note FROM book_import_replace");
	expect_q(fx, "1", "SELECT count(*) FROM book_event WHERE kind = 'import_action' AND text LIKE"
		" 'Axis did not move " FILED_MOBI " (MOBI, %%) to the recycle folder after a Force import: %%'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.state = 'present'"), ==, 2);
}

/* A stop after the old file was moved, and the new one taken away before the
 * next run: the old one is in the recycle folder, and is recorded there, so
 * that a person can put it back and nothing is lost track of. */
static void
test_force_moved_then_new_gone(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };

	force_setup(fx, FORCE_OTHER_NAME, &f);
	force_now(&f);
	f.stop = "retired";
	axis_books_import_folder_test_hook(force_hook, &f);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_cmpuint(f.stopped, ==, 1);
	g_assert_cmpint(g_unlink(f.new_path), ==, 0);
	run(fx);
	g_assert_true(same_bytes(f.old_recycled, f.old->data, f.old->len));
	expect_q(fx, "recycled kept The Saltmere Ledger by Ann Example", "SELECT p.state || ' ' || c.state || ' ' || c.label"
		" FROM book_import_replace p JOIN import_recycle c ON c.id = p.recycle_id");
}

/* The old file's second name in the recycle folder gone right before the
 * names change (B.): nothing is exchanged, for the old file would be left
 * with a temporary name only. */
static void
test_force_no_second_name(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	ActAt act;

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	force_now(&f);
	memset(&act, 0, sizeof(act));
	act.f = &f;
	act.stage = "linked";
	act.act = unlink_recycled;
	axis_books_import_folder_test_hook(act_at, &act);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(act.done);
	force_undone(&f, "Axis could not put the file in the place of the book's file: ");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
}

/* The old file's second name taken out of the recycle folder after the names
 * changed, during a stop or (2) in the run itself: its temporary name, the
 * only one it has, is moved there, and it is not lost.  The same (1) when it
 * has another name elsewhere, which is not Axis's to count on. */
static void
test_force_emptied_meanwhile(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *path = NULL;

	force_setup(fx, FORCE_SAME_NAME, &f);
	if (GPOINTER_TO_INT(data) == 1) {
		g_autofree gchar *seed = g_build_filename(fx->t->dir, "still-seeding", NULL);

		g_assert_cmpint(link(f.old_path, seed), ==, 0);
	}
	force_now(&f);
	if (GPOINTER_TO_INT(data) == 2) {
		ActAt act;

		memset(&act, 0, sizeof(act));
		act.f = &f;
		act.stage = "swapped";
		act.act = unlink_recycled;
		axis_books_import_folder_test_hook(act_at, &act);
		run(fx);
		axis_books_import_folder_test_hook(NULL, NULL);
		g_assert_true(act.done);
	} else {
		f.stop = "swapped";
		axis_books_import_folder_test_hook(force_hook, &f);
		run(fx);
		axis_books_import_folder_test_hook(NULL, NULL);
		g_assert_cmpuint(f.stopped, ==, 1);
		unlink_recycled(&f);
		run(fx);
	}
	expect_state(fx, "New/saltmere.epub", "done");
	g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	g_assert_cmpuint(entries_of(f.folder), ==, 1);
	recycled = q(fx, "SELECT recycle_path FROM import_recycle WHERE state = 'kept'");
	g_assert_nonnull(recycled);
	path = g_build_filename(fx->disk, recycled, NULL);
	g_assert_true(same_bytes(path, f.old->data, f.old->len));
	expect_q(fx, "recycled", "SELECT state FROM book_import_replace");
}

/* A book with several files: every file that Axis lists as present is
 * replaced, one of them of the new file's own name; a file added since the
 * page was shown refuses it. */
static void
test_force_several(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autoptr(AxisBooksImportForce) page = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *second = shelf_path(fx, FILED_MOBI);
	g_autofree gchar *second_recycled = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, SHELF, FILED_MOBI, NULL);
	g_autofree gchar *folder = NULL;
	AxisDbConn *conn;
	gint64 file_id = 0;
	gint dir;

	force_setup(fx, FORCE_SAME_NAME, &f);
	g_assert_true(axis_books_import_item_force_review(fx->books, f.item, &page, &error));
	/* A second file of the book, found by a scan. */
	put(second, mobi->data, mobi->len);
	folder = g_path_get_dirname(second);
	dir = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(dir, >=, 0);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_import_watch_index_file(conn, fx->shelf, fx->volume_id, dir, strrchr(FILED_MOBI, '/') + 1,
		FILED_MOBI, &file_id, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	close(dir);
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO book_file (book_id, file_id, format, size_bytes, came)"
			" SELECT b.id, %" G_GINT64_FORMAT ", 'mobi', %u, 'hand' FROM book b", file_id, mobi->len);

		axis_test_db_exec(fx->t->db, sql);
	}
	g_assert_false(force_as(fx, f.item, page, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	g_clear_pointer(&page, axis_books_import_force_free);
	g_assert_true(axis_books_import_item_force_review(fx->books, f.item, &page, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(page->olds->len, ==, 2);
	g_assert_true(force_as(fx, f.item, page, &error));
	g_assert_no_error(error);
	/* Stopped between the two: the rest is done by the next run. */
	f.stop = "retired";
	axis_books_import_folder_test_hook(force_hook, &f);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_cmpuint(f.stopped, ==, 1);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "done");
	g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	g_assert_true(same_bytes(f.old_recycled, f.old->data, f.old->len));
	g_assert_true(same_bytes(second_recycled, mobi->data, mobi->len));
	g_assert_false(exists(second));
	g_assert_cmpuint(entries_of(f.folder), ==, 1);
	expect_q(fx, "recycled,recycled", "SELECT string_agg(state, ',') FROM book_import_replace");
	expect_q(fx, "epub", "SELECT string_agg(format, ',') FROM book_file");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 2);
	expect_in(fx, FILED " (EPUB, ", "SELECT text FROM book_event WHERE kind = 'upgraded'");
	expect_in(fx, " and " FILED_MOBI " (MOBI, ", "SELECT text FROM book_event WHERE kind = 'upgraded'");
}

/* An old file with another name on its disk, as a download that still seeds
 * has: only the library's name goes to the recycle folder, and the other one
 * and the bytes stay. */
static void
test_force_linked_elsewhere(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autofree gchar *seed = g_build_filename(fx->t->dir, "still-seeding", NULL);

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	g_assert_cmpint(link(f.old_path, seed), ==, 0);
	force_now(&f);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "done");
	g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	g_assert_cmpuint(entries_of(f.folder), ==, 1);
	g_assert_true(same_bytes(seed, f.old->data, f.old->len));
	g_assert_true(same_bytes(f.old_recycled, f.old->data, f.old->len));
	expect_q(fx, "recycled kept", "SELECT p.state || ' ' || c.state FROM book_import_replace p JOIN import_recycle c"
		" ON c.id = p.recycle_id");
}

/* A plugin that is against a file being replaced, or that has a say in it
 * and cannot answer: the person's word is refused with who and why, and
 * nothing is replaced.  Without it, the word is taken. */
static void
test_force_plugin(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GError) error = NULL;
	AxisTestPlugins plugins;

	force_setup(fx, FORCE_OTHER_NAME, &f);
	axis_test_plugins_attach(&plugins, fx->t->db, fx->t->pool, data);
	g_assert_false(force_as(fx, f.item, NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "The plugin "));
	run(fx);
	axis_test_plugins_detach(&plugins);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "duplicate better_format");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_true(same_bytes(f.dropped, f.new->data, f.new->len));
	force_now(&f);
	run(fx);
	force_done_well(&f);
}

/* A replaced file can be put back from Recycled duplicates, beside the new
 * one; one that had the new file's name cannot while that name is taken. */
static void
test_force_put_back(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDownloads) downloads = NULL;
	g_autoptr(AxisProbe) probe = NULL;
	g_autoptr(AxisImport) import = NULL;
	g_autoptr(AxisImportRestore) review = NULL;
	AxisImportRestoreOutcome outcome = AXIS_IMPORT_RESTORE_REFUSED;
	gint64 row;

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	force_now(&f);
	run(fx);
	force_done_well(&f);
	downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, downloads, probe);
	row = n(fx, "SELECT id FROM import_recycle");
	g_assert_true(axis_import_restore_preview(import, row, &review, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(review->label, ==, "The Saltmere Ledger by Ann Example");
	if (forced_same_name(&f)) {
		g_assert_nonnull(review->refused);
		force_done_well(&f);
		return;
	}
	g_assert_null(review->refused);
	g_assert_true(axis_import_restore(import, row, review->digest, "root", &outcome, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_RESTORE_DONE);
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	run(fx);
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	expect_q(fx, "restored", "SELECT state FROM import_recycle");
}

/* What hangs on the old file goes as when a file is removed: the EPUB copy
 * of a MOBI, and a reader's place, which stays with the book in no file; and,
 * for two files of one name, the place too.  A file linked by identification
 * is replaced as any other. */
static void
test_force_what_hangs(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(AxisBooksImportForce) page = NULL;
	g_autoptr(GError) error = NULL;
	gboolean same_name = GPOINTER_TO_INT(data) == FORCE_SAME_NAME;

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion"), ==, same_name ? 0 : 1);
	axis_test_db_exec(fx->t->db, "INSERT INTO app_user (username, password_hash, role) VALUES ('reader', '$argon2id$x',"
		" 'user')");
	axis_test_db_exec(fx->t->db, "INSERT INTO book_place (user_id, book_id, book_file_id, item, page) SELECT u.id, b.id,"
		" f.id, 2, 3 FROM app_user u, book b JOIN book_file f ON f.book_id = b.id WHERE u.username = 'reader'");
	axis_test_db_exec(fx->t->db, "WITH i AS (INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path)"
		" SELECT root_id, library_path_hash(''), 'file', rel_path FROM library_file RETURNING id) UPDATE book_file"
		" SET came = 'identification', identity_id = i.id FROM i");
	g_assert_true(axis_books_import_item_force_review(fx->books, f.item, &page, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(((const AxisBooksImportOld *)g_ptr_array_index(page->olds, 0))->places, ==, 1);
	force_now(&f);
	run(fx);
	force_done_well(&f);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion"), ==, 0);
	expect_q(fx, "2 3 t", "SELECT item || ' ' || page || ' ' || CASE WHEN book_file_id IS NULL THEN 't' ELSE 'f' END"
		" FROM book_place");
}

/* With Clean up after filing on: a better format waits, is filed when a
 * person forces it, and its folder is cleaned up as a filed file's; another
 * second copy of the book is judged again, against the file the book has
 * now, and goes to the recycle folder. */
static void
test_force_with_cleanup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('W');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autoptr(GByteArray) third = saltmere('X');
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *old = shelf_path(fx, FILED_MOBI);

	put(in_inbox(fx, "First/saltmere.mobi"), mobi->data, mobi->len);
	settle(fx);
	g_assert_true(exists(old));
	put(in_inbox(fx, "Later/saltmere.epub"), epub->data, epub->len);
	put_text(fx, "Later/cover.jpg", "cover");
	put(in_inbox(fx, "Third/saltmere.epub"), third->data, third->len);
	later(fx, 60);
	settle(fx);
	expect_state(fx, "Later/saltmere.epub", "duplicate better_format");
	expect_state(fx, "Third/saltmere.epub", "duplicate better_format");
	g_assert_true(force_as(fx, item_of(fx, "Later/saltmere.epub"), NULL, &error));
	g_assert_no_error(error);
	later(fx, 130);
	run(fx);
	expect_state(fx, "Later/saltmere.epub", "done");
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	g_assert_false(exists(old));
	later(fx, 130);
	run(fx);
	run(fx);
	g_assert_false(exists(in_inbox(fx, "Later")));
	expect_state(fx, "Third/saltmere.epub", "gone second_copy");
	g_assert_true(same_bytes(in_recycle(fx, "Third/saltmere.epub"), third->data, third->len));
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_q(fx, "epub", "SELECT string_agg(format, ',') FROM book_file");
}

/* A worse format than the book's file can be forced too, and the page says
 * so; a book handed to an ingest folder, and one without a file, cannot. */
static void
test_force_worse_and_none(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('Y');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autoptr(AxisBooksImportForce) page = NULL;
	g_autofree gchar *filed = shelf_path(fx, FILED);
	gint64 item;

	cleanup_off(fx);
	put(in_inbox(fx, "Old/saltmere.epub"), epub->data, epub->len);
	settle(fx);
	put(in_inbox(fx, "New/saltmere.mobi"), mobi->data, mobi->len);
	later(fx, 60);
	settle(fx);
	expect_state(fx, "New/saltmere.mobi", "duplicate has_file");
	expect_in(fx, "delete it, dismiss it, or select Force import to file it in place of the book's file.",
		"SELECT reason_text FROM book_import_item WHERE path = 'New/saltmere.mobi'");
	item = item_of(fx, "New/saltmere.mobi");
	g_assert_true(axis_books_import_item_force_review(fx->books, item, &page, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(page->worse, ==, "The format profile of this folder (Ebook, any format) names EPUB before MOBI, so "
		"the book would get a format that the profile likes less than the one it has.");
	/* Handed over: not offered, and refused. */
	axis_test_db_exec(fx->t->db, "INSERT INTO book_handover (book_id, volume_id, folder, folder_name, name, format,"
		" size_bytes, inode, sha256, state, handed_at) SELECT b.id, r.volume_id, 'ingest', 'Reader inbox', 'x.epub',"
		" 'epub', 1, 1, repeat('a', 64), 'handed', now() FROM book b, library_root r WHERE r.mode = 'import'");
	g_assert_false(force_as(fx, item, page, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "The book was handed to the ingest folder Reader inbox"));
	g_clear_error(&error);
	axis_test_db_exec(fx->t->db, "DELETE FROM book_handover");
	/* No file any more: the import can be tried again, and nothing is
	 * replaced. */
	g_assert_cmpint(g_unlink(filed), ==, 0);
	axis_test_db_exec(fx->t->db, "DELETE FROM library_file");
	g_assert_false(force_as(fx, item, page, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "The book has no file in a Books folder now, so there is nothing to replace: "
		"select Try the import again on the Import folder page."));
	g_clear_error(&error);
	g_assert_true(axis_books_import_item_retry(fx->books, item, "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "New/saltmere.mobi", "done");
}

/* The replaced file is deleted from the recycle folder as every other is,
 * by the hourly import.cleanup once import.recycle_retention has passed, and
 * with it only its own name there. */
static void
test_force_retention(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDownloads) downloads = NULL;
	g_autoptr(AxisProbe) probe = NULL;
	g_autoptr(AxisImport) import = NULL;
	AxisImportCleanupReport report;

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	force_now(&f);
	/* A stop with the row of the recycle folder still open: the hourly
	 * clean-up leaves it to the import folder's own run. */
	f.stop = GPOINTER_TO_INT(data) == FORCE_SAME_NAME ? "placed" : "retired";
	axis_books_import_folder_test_hook(force_hook, &f);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_cmpuint(f.stopped, ==, 1);
	/* Neither the import folder nor its disk is removed meanwhile: the rows
	 * that say where the file is would go with them. */
	g_assert_false(axis_storage_remove_root(fx->t->storage, fx->inbox, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_storage_remove_volume(fx->t->storage, fx->volume_id, FALSE, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, downloads, probe);
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET retired_at = now() - interval '2 days'");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(import, 0, &report, &error));
	g_assert_no_error(error);
	force_holds(&f);
	expect_q(fx, "moving", "SELECT state FROM import_recycle");
	run(fx);
	force_done_well(&f);
	/* Not yet due: kept. */
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(import, 0, &report, &error));
	g_assert_no_error(error);
	force_done_well(&f);
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now() - interval '1 minute'");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(import, 0, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.removed, ==, 1);
	g_assert_false(exists(f.old_recycled));
	g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	expect_q(fx, "removed", "SELECT state FROM import_recycle");
}

/* A run that stops at @stage, as if the daemon died there. */
static void
force_stop_at(
	Forced      *f,
	const gchar *stage
){
	f->stop = stage;
	f->stopped = 0;
	axis_books_import_folder_test_hook(force_hook, f);
	run(f->fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	if (f->stopped != 1)
		g_error("the stage %s was met %u times", stage, f->stopped);
	f->stop = NULL;
}

/* A run in which @act is done at @stage, and that goes on. */
static void
force_act_at(
	Forced      *f,
	const gchar *stage,
	void       (*act)(Forced *f)
){
	ActAt at;

	memset(&at, 0, sizeof(at));
	at.f = f;
	at.stage = stage;
	at.act = act;
	axis_books_import_folder_test_hook(act_at, &at);
	run(f->fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_true(at.done);
}

static void
storage_read_only(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, on ? "true" : "false", &error));
	g_assert_no_error(error);
}

/* A Force import that waits: its card and its notice say so, with @why, and
 * say nothing of the book's file that they cannot know; what a run finds the
 * same says nothing new. */
static void
force_waits(
	Forced      *f,
	const gchar *why
){
	Fixture *fx = f->fx;
	g_autoptr(GPtrArray) items = NULL;
	g_autofree gchar *text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = 'New/saltmere.epub'"
		" ORDER BY id DESC LIMIT 1");
	g_autofree gchar *stamp = q(fx, "SELECT updated_at::text FROM book_import_item WHERE id = %" G_GINT64_FORMAT,
		f->item);
	const AxisAttentionItem *notice;

	expect_state(fx, "New/saltmere.epub", "placing force_waits");
	g_assert_nonnull(text);
	if (strstr(text, why) == NULL)
		g_error("\"%s\" is not in \"%s\"", why, text);
	g_assert_null(strstr(text, "keeps its file"));
	items = notices(fx);
	notice = notice_of(items, "books.import_folder", f->item);
	g_assert_nonnull(notice);
	g_assert_nonnull(strstr(notice->tail, "Axis stopped while it put this file in the place of its book's file, and "
		"waits before it goes on: the page says for what"));
	run(fx);
	expect_q(fx, stamp, "SELECT updated_at::text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f->item);
	/* The rows that say where the two files are: the old one's in the recycle
	 * folder is open (of another name, it was not touched yet), and the word
	 * is there. */
	expect_q(fx, f->how == FORCE_OTHER_NAME ? "asked -" : "asked moving", "SELECT p.state || ' ' || coalesce(c.state, '-')"
		" FROM book_import_replace p LEFT JOIN import_recycle c ON c.id = p.recycle_id");
}

/* What a stop leaves of two files of one name, and the book's folder that
 * cannot be opened, or is not there, on the next run: Axis forgets neither
 * file, whichever of them has the book's name, says what it waits for, and
 * ends the import once the folder is back.  (@data: how the files lie, + 100
 * for a folder that a person renamed.) */
static void
test_force_folder_away(Fixture *fx, gconstpointer data)
{
	/* (Those at which the exchange may have been made, for all that can be
	 * told without the folder.  A copy's claimed file is in the work area all
	 * the while; on one disk, a file that has its claimed name was not put
	 * beside the other yet, and goes back.) */
	static const gchar *const on_one_disk[] = { "staged", "swapped", "placed" };
	static const gchar *const copied[] = { "linked", "swapped", "placed" };
	ForceHow how = GPOINTER_TO_INT(data) % 100;
	const gchar *const *stages = how == FORCE_SAME_NAME ? on_one_disk : copied;
	gboolean renamed = GPOINTER_TO_INT(data) >= 100;
	g_auto(Forced) f = { 0 };
	guint i;

	if (!renamed && geteuid() == 0) {
		g_test_skip("root opens any folder");
		return;
	}
	force_setup(fx, how, &f);
	for (i = 0; i < G_N_ELEMENTS(on_one_disk); i++) {
		g_autofree gchar *aside = g_strdup_printf("%s (second edition)", f.folder);
		g_autofree gchar *why = NULL;
		g_autoptr(GError) error = NULL;

		g_test_message("stopped at %s", stages[i]);
		if (i > 0)
			force_again(&f);
		force_now(&f);
		force_stop_at(&f, stages[i]);
		if (renamed)
			g_assert_cmpint(g_rename(f.folder, aside), ==, 0);
		else
			g_assert_cmpint(g_chmod(f.folder, 0), ==, 0);
		run(fx);
		why = renamed ? g_strdup_printf("Axis waits for the folder %s, which is not there now.", f.folder) :
			g_strdup_printf("Axis waits, since it cannot look into the folder %s now (Permission denied).", f.folder);
		force_waits(&f, why);
		later(fx, 7200);
		run(fx);
		force_waits(&f, why);
		/* Neither the Books folder nor the book is let go meanwhile. */
		g_assert_false(axis_storage_remove_root(fx->t->storage, f.new_shelf, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
		g_clear_error(&error);
		g_assert_false(axis_books_remove(fx->books, n(fx, "SELECT id FROM book"), "root", &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_IN_FLIGHT);
		g_clear_error(&error);
		if (renamed)
			g_assert_cmpint(g_rename(aside, f.folder), ==, 0);
		else
			g_assert_cmpint(g_chmod(f.folder, 0755), ==, 0);
		run(fx);
		force_done_well(&f);
		run(fx);
		force_done_well(&f);
	}
}

/* The same for a file that replaces one of another name, stopped when it had
 * its place and no record of it: the folder closed, or renamed, or the file
 * not readable.  With an empty folder in its place, the import ends, and says
 * that the book keeps its file only while that is at its place. */
static void
test_force_place_away(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autofree gchar *aside = NULL;
	g_autofree gchar *moved = NULL;

	if (geteuid() == 0) {
		g_test_skip("root opens any folder");
		return;
	}
	force_setup(fx, FORCE_OTHER_NAME, &f);
	force_now(&f);
	force_stop_at(&f, "placed");
	g_assert_cmpint(g_chmod(f.folder, 0), ==, 0);
	run(fx);
	force_waits(&f, "Axis waits, since it cannot look into the folder Ann Example/The Saltmere Ledger of the Books folder "
		"books now (Permission denied).");
	g_assert_cmpint(g_chmod(f.folder, 0755), ==, 0);
	g_assert_cmpint(g_chmod(f.new_path, 0), ==, 0);
	run(fx);
	force_waits(&f, "now (the file in it cannot be read).");
	g_assert_cmpint(g_chmod(f.new_path, 0644), ==, 0);
	run(fx);
	force_done_well(&f);

	force_again(&f);
	force_now(&f);
	force_stop_at(&f, "placed");
	aside = g_strdup_printf("%s (second edition)", f.folder);
	g_assert_cmpint(g_rename(f.folder, aside), ==, 0);
	run(fx);
	force_waits(&f, "Axis waits for the folder Ann Example/The Saltmere Ledger of the Books folder books, which is not "
		"there now.");
	g_assert_cmpint(g_rename(aside, f.folder), ==, 0);
	run(fx);
	force_done_well(&f);

	force_again(&f);
	force_now(&f);
	force_stop_at(&f, "placed");
	g_assert_cmpint(g_rename(f.folder, aside), ==, 0);
	run(fx);
	g_assert_cmpint(g_mkdir(f.folder, 0755), ==, 0);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
	expect_in(fx, "Axis did not finish the Force import of this file. Axis cannot find the file it was moving. It looked "
		"for New/saltmere.epub in the import folder, ", "SELECT reason_text FROM book_import_item WHERE id = %"
		G_GINT64_FORMAT, f.item);
	moved = g_build_filename(aside, strrchr(FILED, '/') + 1, NULL);
	g_assert_true(same_bytes(moved, f.new->data, f.new->len));
}

static void
folder_refuses(Forced *f)
{
	g_assert_cmpint(g_chmod(f->folder, 0555), ==, 0);
}

/* No stop at all: the book's folder refuses the exchange, and the way back,
 * and cannot be opened on a later run.  The new file, beside the other under
 * a temporary name, is not forgotten. */
static void
test_force_folder_refuses(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };

	if (geteuid() == 0) {
		g_test_skip("root writes to any folder");
		return;
	}
	force_setup(fx, FORCE_SAME_NAME, &f);
	force_now(&f);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*stays under its temporary name for now*");
	force_act_at(&f, "staged", folder_refuses);
	run(fx);
	force_waits(&f, "and cannot take it back out of there now (");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_cmpint(g_chmod(f.folder, 0), ==, 0);
	run(fx);
	force_waits(&f, "since it cannot look into the folder ");
	g_assert_cmpint(g_chmod(f.folder, 0755), ==, 0);
	run(fx);
	force_done_well(&f);
}

/* A disk that is read-only, or a folder that refuses, right after the names
 * changed: the old file's temporary name cannot go, so nothing is recorded,
 * and the next run that can take it away ends the import with nothing left
 * over. */
static void
test_force_temporary_stays(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	force_now(&f);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*the temporary name .axis-partial-* stays*");
	force_act_at(&f, "swapped", read_only_on);
	force_holds(&f);
	g_assert_cmpuint(entries_of(f.folder), ==, 2);
	expect_q(fx, "asked moving", "SELECT p.state || ' ' || c.state FROM book_import_replace p JOIN import_recycle c"
		" ON c.id = p.recycle_id");
	run(fx);
	g_assert_cmpuint(entries_of(f.folder), ==, 2);
	storage_read_only(fx, FALSE);
	run(fx);
	force_done_well(&f);
	if (geteuid() == 0)
		return;
	force_again(&f);
	force_now(&f);
	force_act_at(&f, "swapped", folder_refuses);
	force_waits(&f, "This file is the book's file now.");
	g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	g_assert_cmpint(g_chmod(f.folder, 0755), ==, 0);
	run(fx);
	force_done_well(&f);
}

/* The Books folder, and the book, stay in Axis while a file is on its way
 * into them or out of them: the rows that say where the two files are would
 * go with them. */
static void
test_force_nothing_removed(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		ForceHow     how;
		const gchar *stage;
	} cases[] = {
		{ FORCE_SAME_NAME, "claimed" }, { FORCE_SAME_NAME, "staged" }, { FORCE_SAME_NAME, "swapped" },
		{ FORCE_OTHER_NAME, "placed" }, { FORCE_OTHER_NAME, "retired" }
	};
	const gchar *want = data;
	g_auto(Forced) f = { 0 };
	gboolean any = FALSE;
	guint i;

	force_setup(fx, strcmp(want, "same") == 0 ? FORCE_SAME_NAME : FORCE_OTHER_NAME, &f);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GError) error = NULL;
		gboolean out = strcmp(cases[i].stage, "retired") == 0;
		gint64 book;

		if (cases[i].how != f.how)
			continue;
		g_test_message("stopped at %s", cases[i].stage);
		if (any)
			force_again(&f);
		any = TRUE;
		force_now(&f);
		force_stop_at(&f, cases[i].stage);
		g_assert_false(axis_storage_remove_root(fx->t->storage, f.new_shelf, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
		g_assert_nonnull(strstr(error->message, out ? "Axis is moving 1 file of this folder to the recycle folder of its "
			"disk" : "Axis is moving 1 file of an import folder into this folder, "));
		g_assert_nonnull(strstr(error->message, "then remove it."));
		g_clear_error(&error);
		book = n(fx, "SELECT id FROM book");
		g_assert_false(axis_books_remove(fx->books, book, "root", &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_IN_FLIGHT);
		g_assert_nonnull(strstr(error->message, out ? "Axis is moving a replaced file of this book to the recycle folder" :
			"Axis is moving a file of an import folder to this book"));
		g_assert_nonnull(strstr(error->message, "try again"));
		g_clear_error(&error);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'removed'"), ==, 0);
		run(fx);
		force_done_well(&f);
	}
	/* Once it ended, both go as they always could. */
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_books_remove(fx->books, n(fx, "SELECT id FROM book"), "root", &error));
		g_assert_no_error(error);
		g_assert_true(axis_storage_remove_root(fx->t->storage, f.new_shelf, &error));
		g_assert_no_error(error);
		g_assert_true(same_bytes(f.new_path, f.new->data, f.new->len));
	}
}

static void
new_taken_away(Forced *f)
{
	g_assert_cmpint(g_unlink(f->new_path), ==, 0);
}

static void
new_edited(Forced *f)
{
	gint fd = open(f->new_path, O_WRONLY | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pwrite(fd, "Z", 1, 3000), ==, 1);
	close(fd);
}

/* A Force import that ended while the book's name led to neither of the two
 * files: said so, and never that the book keeps its file; the old one is
 * whole in the recycle folder, by its one name, and a person finds it under
 * Recycled duplicates; the new one, when it was copied, is back in the import
 * folder. */
static void
force_neither(Forced *f)
{
	Fixture *fx = f->fx;
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	struct stat st;

	expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
	expect_in(fx, "Axis did not finish the Force import of this file. Axis was putting this file in the place of the "
		"book's file " FILED " when it stopped, and that name leads to neither of the two now: the file there changed, "
		"or somebody moved, replaced or removed it. The book's old file is in the recycle folder of its disk "
		"(.axis-recycle/", "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f->item);
	expect_in(fx, "), and Axis deletes it from there after 2 days. To keep it, open Duplicates, then Recycled duplicates, "
		"and put it back.", "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f->item);
	g_assert_true(same_bytes(f->old_recycled, f->old->data, f->old->len));
	g_assert_cmpint(g_lstat(f->old_recycled, &st), ==, 0);
	g_assert_cmpuint((guint)st.st_nlink, ==, 1);
	expect_q(fx, "kept root t", "SELECT state || ' ' || by_user || ' ' || CASE WHEN label LIKE '%%/" FILED "' AND"
		" remove_after > now() + interval '47 hours' THEN 't' ELSE 'f' END FROM import_recycle");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);
	g_assert_cmpuint(entries_of(work), ==, 0);
	if (f->how == FORCE_SAME_NAME_COPY)
		g_assert_true(same_bytes(f->dropped, f->new->data, f->new->len));
	else
		expect_in(fx, "If the book's folder is somewhere else now, this file is in it, under that name or as "
			".axis-partial-", "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f->item);
}

/* What a person did with the new file after the names changed and before the
 * next run: taken away, or changed; and the whole folder deleted, for which
 * Axis waits until there is one again. */
static void
test_force_neither(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	force_now(&f);
	force_stop_at(&f, "swapped");
	new_taken_away(&f);
	run(fx);
	force_neither(&f);
	g_assert_cmpuint(entries_of(f.folder), ==, 0);

	force_again(&f);
	force_now(&f);
	force_stop_at(&f, "placed");
	new_edited(&f);
	run(fx);
	force_neither(&f);
	g_assert_cmpuint(entries_of(f.folder), ==, 1);

	force_again(&f);
	force_now(&f);
	force_stop_at(&f, "swapped");
	{
		g_autofree gchar *temp = q(fx, "SELECT dest_temp FROM book_import_item WHERE state = 'placing'");
		g_autofree gchar *path = g_build_filename(f.folder, temp, NULL);

		g_assert_cmpint(g_unlink(path), ==, 0);
		new_taken_away(&f);
		g_assert_cmpint(g_rmdir(f.folder), ==, 0);
	}
	run(fx);
	force_waits(&f, "If you deleted it, make an empty folder of that name: Axis then ends this import, and says where the "
		"book's old file is.");
	g_assert_cmpint(g_mkdir(f.folder, 0755), ==, 0);
	run(fx);
	force_neither(&f);

	/* And the old one taken out of the recycle folder, too. */
	force_again(&f);
	force_now(&f);
	force_stop_at(&f, "placed");
	new_taken_away(&f);
	unlink_recycled(&f);
	run(fx);
	expect_in(fx, "removed it. The book's old file is no longer in the recycle folder of its disk either.", "SELECT"
		" reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f.item);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
}

/* What cannot be looked at for a time after a stop (the file at the book's
 * name, the recycle folder, the work area): Axis waits, says for what, and
 * goes on once it can. */
static void
test_force_unseen(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autofree gchar *work = g_build_filename(fx->disk, AXIS_VOLUME_WORK_DIR, NULL);
	g_autofree gchar *recycle = NULL;

	if (geteuid() == 0) {
		g_test_skip("root reads everything");
		return;
	}
	force_setup(fx, GPOINTER_TO_INT(data), &f);
	force_now(&f);
	force_stop_at(&f, "swapped");
	g_assert_cmpint(g_chmod(f.new_path, 0), ==, 0);
	run(fx);
	force_waits(&f, "Axis waits, since it cannot read the file The Saltmere Ledger - Ann Example.epub in the folder ");
	g_assert_cmpint(g_chmod(f.new_path, 0644), ==, 0);
	run(fx);
	force_done_well(&f);

	force_again(&f);
	force_now(&f);
	force_stop_at(&f, "swapped");
	recycle = g_strndup(f.old_recycled, (gsize)(strstr(f.old_recycled, AXIS_VOLUME_RECYCLE_DIR) - f.old_recycled) +
		strlen(AXIS_VOLUME_RECYCLE_DIR));
	g_assert_cmpint(g_chmod(recycle, 0), ==, 0);
	run(fx);
	force_waits(&f, "cannot look at the recycle folder of the disk now");
	g_assert_cmpint(g_chmod(recycle, 0755), ==, 0);
	run(fx);
	force_done_well(&f);

	if (f.how != FORCE_SAME_NAME)
		return;
	force_again(&f);
	force_now(&f);
	force_stop_at(&f, "staged");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*stays under its temporary name for now*");
	g_assert_cmpint(g_chmod(work, 0600), ==, 0);
	run(fx);
	force_waits(&f, "cannot take it back out of there now (Permission denied).");
	g_assert_cmpint(g_chmod(work, 0700), ==, 0);
	run(fx);
	force_done_well(&f);
}

/* A file that was given back right before a stop has its first name again:
 * nothing waits for the book's folder, whatever became of that. */
static void
test_force_given_back(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autofree gchar *temp = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *aside = NULL;

	force_setup(fx, FORCE_SAME_NAME, &f);
	force_now(&f);
	force_stop_at(&f, "staged");
	temp = q(fx, "SELECT dest_temp FROM book_import_item WHERE state = 'placing'");
	path = g_build_filename(f.folder, temp, NULL);
	g_assert_cmpint(g_rename(path, f.dropped), ==, 0);
	aside = g_strdup_printf("%s aside", f.folder);
	g_assert_cmpint(g_rename(f.folder, aside), ==, 0);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
	expect_in(fx, "Axis did not finish the Force import of this file. The book's file " FILED " is no longer at its place.",
		"SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f.item);
	g_assert_true(same_bytes(f.dropped, f.new->data, f.new->len));
	/* (The old file's second name may be its only one, for all that is known
	 * of the folder: it is kept for its time, and listed.) */
	g_assert_true(same_bytes(f.old_recycled, f.old->data, f.old->len));
	expect_q(fx, "kept", "SELECT state FROM import_recycle");
}

static void
old_taken_away(Forced *f)
{
	g_assert_cmpint(g_unlink(f->old_path), ==, 0);
}

/* The book's file deleted by a person during a stop that left it a second
 * name in the recycle folder: that name is its only one, and it stays there
 * for its time. */
static void
test_force_old_gone(Fixture *fx, gconstpointer data)
{
	static const gchar *const stages[] = { "linked", "staged", NULL };
	g_auto(Forced) f = { 0 };
	guint i;

	force_setup(fx, FORCE_SAME_NAME, &f);
	for (i = 0; stages[i] != NULL; i++) {
		if (i > 0)
			force_again(&f);
		force_now(&f);
		force_stop_at(&f, stages[i]);
		old_taken_away(&f);
		run(fx);
		expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
		expect_in(fx, "Axis did not finish the Force import of this file. The book's file " FILED " is no longer at its "
			"place.", "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f.item);
		g_assert_true(same_bytes(f.dropped, f.new->data, f.new->len));
		g_assert_true(same_bytes(f.old_recycled, f.old->data, f.old->len));
		expect_q(fx, "kept", "SELECT state FROM import_recycle");
	}
}

/* The hourly clean-up of the recycle folders, with everything in them due. */
static void
recycle_cleanup(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDownloads) downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_autoptr(AxisProbe) probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	g_autoptr(AxisImport) import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, downloads, probe);
	AxisImportCleanupReport report;

	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET retired_at = now() - interval '3 days',"
		" remove_after = CASE WHEN remove_after IS NOT NULL THEN now() - interval '1 minute' END");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(import, 0, &report, &error));
	g_assert_no_error(error);
}

/* A disk that is read-only right after the book's file got its second name:
 * nothing is replaced, the second name is recorded, and goes with the recycle
 * folder's time, while the book's file stays; and a second name that is still
 * there when that file is replaced later is not taken for its move. */
static void
test_force_second_name_left(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autofree gchar *dir = NULL;

	force_setup(fx, FORCE_SAME_NAME, &f);
	force_now(&f);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*was not named back*");
	force_act_at(&f, "linked", read_only_on);
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	expect_state(fx, "New/saltmere.epub", "held force_failed");
	expect_q(fx, "kept t", "SELECT state || ' ' || CASE WHEN recycle_path LIKE '.axis-recycle/%%' THEN 't' ELSE 'f' END"
		" FROM import_recycle");
	storage_read_only(fx, FALSE);
	recycle_cleanup(fx);
	g_assert_false(exists(f.old_recycled));
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	expect_q(fx, "removed", "SELECT state FROM import_recycle");
	forced_clear(&f);

	/* (A book of its own: what was held stays held.) */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET claim_name = NULL, state = 'gone', finished_at = now()");
	{
		g_autofree gchar *work = g_build_filename(fx->disk, AXIS_VOLUME_WORK_DIR, NULL);
		g_autoptr(GDir) held = g_dir_open(work, 0, NULL);
		const gchar *name;

		while ((name = g_dir_read_name(held)) != NULL) {
			g_autofree gchar *path = g_build_filename(work, name, NULL);

			g_assert_cmpint(g_unlink(path), ==, 0);
		}
	}
	axis_test_db_exec(fx->t->db, "DELETE FROM library_file");
	axis_test_db_exec(fx->t->db, "DELETE FROM book");
	{
		g_autofree gchar *filed = shelf_path(fx, FILED);

		g_assert_cmpint(g_unlink(filed), ==, 0);
	}
	force_setup(fx, FORCE_OTHER_NAME, &f);
	axis_test_db_exec(fx->t->db, "DELETE FROM import_recycle");
	axis_test_db_exec(fx->t->db, "DELETE FROM book_event");
	dir = g_path_get_dirname(f.old_recycled);
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_cmpint(link(f.old_path, f.old_recycled), ==, 0);
	axis_test_db_exec(fx->t->db, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size, how,"
		" state, label, remove_after) SELECT volume_id, 'books/' || rel_path, '.axis-recycle/books/' || rel_path, inode,"
		" size, 'linked', 'kept', 'left', now() + interval '1 minute' FROM library_file");
	force_now(&f);
	force_stop_at(&f, "retiring");
	run(fx);
	expect_q(fx, "gone", "SELECT state FROM import_recycle WHERE label = 'left'");
	axis_test_db_exec(fx->t->db, "DELETE FROM import_recycle WHERE label = 'left'");
	force_done_well(&f);
}

/* The file in the import folder is the book's own, under another name of the
 * same file: there is nothing to replace, and the page says that, in place of
 * a change that nobody made. */
static void
test_force_own_file(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GError) error = NULL;

	force_setup(fx, FORCE_SAME_NAME, &f);
	g_assert_cmpint(g_unlink(f.dropped), ==, 0);
	g_assert_cmpint(link(f.old_path, f.dropped), ==, 0);
	later(fx, 60);
	settle(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "duplicate has_file");
	g_assert_false(force_as(fx, item_of(fx, "New/saltmere.epub"), NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_cmpstr(error->message, ==, "This file is the book's own file " FILED " under another name (a hard link), so "
		"there is nothing to replace. If you do not want it in the import folder, delete it there: the book keeps its "
		"file.");
}

static void
folder_flush_fails(Forced *f)
{
	axis_volume_write_test_fail_folder_sync(TRUE);
}

/* No name of the old file goes while the new one, or what says where the old
 * one is, is not known to be on the disk: before the names change, after it,
 * and before the old file of another name moves. */
static void
test_force_flush(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	gboolean same = GPOINTER_TO_INT(data) != FORCE_OTHER_NAME;

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	force_now(&f);
	if (f.how == FORCE_SAME_NAME_COPY)
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*the temporary name .axis-partial-* stays*");
	force_act_at(&f, same ? "swapped" : "recorded", folder_flush_fails);
	force_holds(&f);
	if (same) {
		force_waits(&f, f.how == FORCE_SAME_NAME ? "Axis waits before it records that: a folder that holds the file could "
			"not be flushed to the disk." : "(its folder in the recycle folder could not be flushed to the disk).");
		g_assert_cmpuint(entries_of(f.folder), ==, 2);
	} else {
		run(fx);
		g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
		expect_in(fx, "The file that was filed in its place, or its folder, could not be flushed to the disk, so this one "
			"stays until it can.", "SELECT note FROM book_import_replace WHERE state = 'asked'");
	}
	axis_volume_write_test_fail_folder_sync(FALSE);
	run(fx);
	force_done_well(&f);
	if (f.how == FORCE_SAME_NAME_COPY)
		return;	/* (A copy is flushed as it is made.) */

	/* The new file's own data. */
	force_again(&f);
	force_now(&f);
	axis_volume_write_test_fail_file_sync(TRUE);
	run(fx);
	if (same) {
		force_undone(&f, "Axis could not flush this file to the disk, so it did not put it in the place of the book's "
			"file.");
		g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	} else {
		run(fx);
		expect_state(fx, "New/saltmere.epub", "done");
		g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
		expect_in(fx, "could not be flushed to the disk", "SELECT note FROM book_import_replace WHERE state = 'asked'");
	}
	axis_volume_write_test_fail_file_sync(FALSE);
	if (same)
		force_now(&f);
	run(fx);
	force_done_well(&f);
}

/* A second file of the book, on its disk and in the library's index. */
static void
add_book_file(Forced *f)
{
	Fixture *fx = f->fx;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = g_path_get_dirname(f->old_path);
	g_autofree gchar *path = g_build_filename(folder, "added.pdf", NULL);
	g_autofree gchar *sql = NULL;
	AxisDbConn *conn;
	gint64 file_id = 0;
	gint dir;

	put(path, (const guint8 *)"added", 5);
	dir = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(dir, >=, 0);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_import_watch_index_file(conn, f->old_shelf, fx->volume_id, dir, "added.pdf",
		"Ann Example/The Saltmere Ledger/added.pdf", &file_id, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	close(dir);
	sql = g_strdup_printf("INSERT INTO book_file (book_id, file_id, format, size_bytes, came) SELECT b.id, %"
		G_GINT64_FORMAT ", 'pdf', 5, 'hand' FROM book b", file_id);
	axis_test_db_exec(fx->t->db, sql);
}

static void
index_other_inode(Forced *f)
{
	axis_test_db_exec(f->fx->t->db, "UPDATE library_file SET inode = inode + 1");
}

static void
index_other_size(Forced *f)
{
	axis_test_db_exec(f->fx->t->db, "UPDATE library_file SET size = size + 1");
}

/* The book as the library knows it, judged once more with the book held,
 * right before anything of it is touched: a file added meanwhile, or one that
 * a scan found to be another, ends the word, and nothing is replaced. */
static void
test_force_book_changed(Fixture *fx, gconstpointer data)
{
	static void (*const acts[])(Forced *f) = { index_other_inode, index_other_size, add_book_file };
	g_auto(Forced) f = { 0 };
	guint i;

	force_setup(fx, GPOINTER_TO_INT(data), &f);
	for (i = 0; i < G_N_ELEMENTS(acts); i++) {
		if (i > 0)
			force_again(&f);
		force_now(&f);
		force_act_at(&f, "place", acts[i]);
		expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
		expect_in(fx, "The files that Axis lists for the book are not the ones the page showed any more.", "SELECT"
			" reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f.item);
		g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
		g_assert_true(same_bytes(f.dropped, f.new->data, f.new->len));
		g_assert_false(exists(f.old_recycled));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	}
}

/* The book's file edited while the new one was copied to its disk: not the
 * file that the page showed, so nothing is replaced. */
static void
test_force_edited_during_copy(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };

	force_setup(fx, FORCE_SAME_NAME_COPY, &f);
	force_now(&f);
	force_act_at(&f, "copy", edit_old);
	force_undone(&f, "is not the one the page showed any more: it changed, or another file has its name now.");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
}

/* What the run looks at before it claims anything: a book's file that changed
 * since the word, and another folder to file into, stop it with the new file
 * never moved. */
static void
test_force_before_the_claim(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autofree gchar *disk2 = NULL;
	gint64 shelf2;

	force_setup(fx, FORCE_SAME_NAME, &f);
	force_now(&f);
	edit_old(&f);
	axis_books_import_folder_test_hook(force_hook, &f);
	run(fx);
	axis_books_import_folder_test_hook(NULL, NULL);
	g_assert_cmpuint(f.stages, ==, 0);
	force_undone(&f, "is not the one the page showed any more");

	disk2 = axis_test_library_disk(fx->t, "disk2");
	shelf2 = axis_test_library_add_root(fx->t, axis_test_library_add_volume_beside(fx->t, disk2, "Disk two"), disk2,
		"shelf", AXIS_MEDIA_BOOKS);
	force_now(&f);
	files_into(fx, shelf2);
	run(fx);
	force_undone(&f, "The folder that this import folder's books are filed into is not the one the page showed any more.");

	/* Once it began, it goes where the page said. */
	files_into(fx, fx->shelf);
	force_now(&f);
	force_stop_at(&f, "staged");
	files_into(fx, shelf2);
	run(fx);
	force_done_well(&f);
}

/* An old file of another name stays when the new one is not the book's any
 * more: a person took the link away before the next run. */
static void
test_force_new_unlinked(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };

	force_setup(fx, FORCE_OTHER_NAME, &f);
	force_now(&f);
	force_stop_at(&f, "recorded");
	axis_test_db_exec(fx->t->db, "DELETE FROM book_file WHERE format = 'epub'");
	run(fx);
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_false(exists(f.old_recycled));
	expect_q(fx, "left The file that was filed in its place is not the book's file any more, so this one stays.",
		"SELECT state || ' ' || note FROM book_import_replace");
}

/* A failure of the database before anything moved ends the word: the file
 * waits for the person again, and nothing is replaced an hour on. */
static void
test_force_database_fails(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };

	force_setup(fx, FORCE_SAME_NAME, &f);
	force_now(&f);
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION no_move() RETURNS trigger LANGUAGE plpgsql AS"
		" $$ BEGIN RAISE EXCEPTION 'not now'; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER no_move BEFORE UPDATE ON book_import_item FOR EACH ROW"
		" WHEN (NEW.state = 'placing') EXECUTE FUNCTION no_move()");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*a file of an import folder failed*");
	run(fx);
	axis_test_db_exec(fx->t->db, "DROP TRIGGER no_move ON book_import_item");
	expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
	expect_in(fx, "not now", "SELECT reason_text FROM book_import_item WHERE id = %" G_GINT64_FORMAT, f.item);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);
	later(fx, 7200);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "duplicate force_failed");
	g_assert_true(same_bytes(f.old_path, f.old->data, f.old->len));
	g_assert_true(same_bytes(f.dropped, f.new->data, f.new->len));
}

/* A forced file waits for no other: not for one beside it that still settles,
 * and not for a better format of the book that waits for a person. */
static void
test_force_waits_for_none(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('Y');
	g_autoptr(GByteArray) better = saltmere('V');
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *forced = shelf_path(fx, FILED_MOBI);
	gboolean settling = GPOINTER_TO_INT(data) != 0;

	cleanup_off(fx);
	put(in_inbox(fx, "Old/saltmere.epub"), epub->data, epub->len);
	settle(fx);
	put(in_inbox(fx, "New/saltmere.mobi"), mobi->data, mobi->len);
	if (!settling)
		put(in_inbox(fx, "Better/saltmere.epub"), better->data, better->len);
	later(fx, 60);
	settle(fx);
	expect_state(fx, "New/saltmere.mobi", "duplicate has_file");
	g_assert_true(force_as(fx, item_of(fx, "New/saltmere.mobi"), NULL, &error));
	g_assert_no_error(error);
	if (settling)
		put(in_inbox(fx, "New/other.epub"), better->data, better->len);
	else
		axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET state = 'waiting', reason = 'name_taken'"
			" WHERE path = 'Better/saltmere.epub'");
	run(fx);
	expect_state(fx, "New/saltmere.mobi", "done");
	g_assert_true(same_bytes(forced, mobi->data, mobi->len));
	g_assert_false(exists(filed));
	if (settling)
		expect_state(fx, "New/other.epub", "settling");
}

/* Another file of the old one's name and size in the recycle folder is not
 * taken for it after a stop: the old one is moved there under a name of its
 * own. */
static void
test_force_other_in_recycle(Fixture *fx, gconstpointer data)
{
	g_auto(Forced) f = { 0 };
	g_autoptr(GByteArray) other = g_byte_array_new();
	g_autofree gchar *second = NULL;

	force_setup(fx, FORCE_OTHER_NAME, &f);
	force_now(&f);
	force_stop_at(&f, "retiring");
	g_byte_array_append(other, f.old->data, f.old->len);
	other->data[4000] = 'Q';
	put(f.old_recycled, other->data, other->len);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "done");
	g_assert_false(exists(f.old_path));
	g_assert_true(same_bytes(f.old_recycled, other->data, other->len));
	second = g_strdup_printf("%s.1", f.old_recycled);
	g_assert_true(same_bytes(second, f.old->data, f.old->len));
	expect_q(fx, "recycled t", "SELECT p.state || ' ' || CASE WHEN c.recycle_path LIKE '%%.mobi.1' THEN 't' ELSE 'f' END"
		" FROM book_import_replace p JOIN import_recycle c ON c.id = p.recycle_id");
}

/* The other files that wait for the book, as the page that asks says it of
 * each, and what becomes of them: one that is of no better format than the
 * new file goes to the recycle folder when Clean up after filing is on, one
 * of a better format waits on, and with the setting off each stays. */
static void
test_force_others(Fixture *fx, gconstpointer data)
{
	gboolean cleanup = GPOINTER_TO_INT(data) != 0;
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) mobi = saltmere_mobi();
	g_autoptr(GByteArray) first = saltmere('K');
	g_autoptr(GByteArray) second = saltmere('L');
	g_autoptr(GByteArray) third = saltmere('M');
	g_autoptr(AxisBooksImportForce) page = NULL;
	guint i;

	if (!cleanup)
		cleanup_off(fx);
	put(in_inbox(fx, "Old/saltmere.mobi"), mobi->data, mobi->len);
	settle(fx);
	put(in_inbox(fx, "New/saltmere.epub"), first->data, first->len);
	put(in_inbox(fx, "Second/saltmere.epub"), second->data, second->len);
	put(in_inbox(fx, "Third/saltmere.epub"), third->data, third->len);
	later(fx, 60);
	settle(fx);
	expect_state(fx, "Second/saltmere.epub", "duplicate better_format");
	expect_state(fx, "Third/saltmere.epub", "duplicate better_format");
	/* (As a file of a format between the two would wait: the forced one is an
	 * AZW3 for the rules.) */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET format = 'azw3' WHERE path IN ('New/saltmere.epub',"
		" 'Second/saltmere.epub')");
	g_assert_true(axis_books_import_item_force_review(fx->books, item_of(fx, "New/saltmere.epub"), &page, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(page->others->len, ==, 2);
	g_assert_true(force_as(fx, item_of(fx, "New/saltmere.epub"), page, &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "New/saltmere.epub", "done");
	for (i = 0; i < 3; i++) {
		later(fx, 130);
		run(fx);
	}
	for (i = 0; i < page->others->len; i++) {
		const AxisBooksImportOther *other = g_ptr_array_index(page->others, i);
		gboolean is_second = strcmp(other->path, "Second/saltmere.epub") == 0;
		const GByteArray *bytes = is_second ? second : third;

		g_assert_cmpstr(other->folder_name, ==, "Book inbox");
		g_assert_cmpuint(other->size, ==, bytes->len);
		g_assert_cmpint(other->format, ==, is_second ? AXIS_BOOK_FORMAT_AZW3 : AXIS_BOOK_FORMAT_EPUB);
		g_assert_cmpint(other->better, ==, !is_second);
		g_assert_cmpint(other->recycled, ==, is_second && cleanup);
		/* What came of it is what the page said. */
		g_assert_cmpint(same_bytes(in_recycle(fx, other->path), bytes->data, bytes->len), ==, other->recycled);
		g_assert_cmpint(same_bytes(in_inbox(fx, other->path), bytes->data, bytes->len), ==, !other->recycled);
		expect_state(fx, other->path, other->recycled ? "gone second_copy" : other->better ? "duplicate better_format" :
			"duplicate has_file");
	}
}

/* ── What goes by itself, and what waits (attack on Books, part A) ── */

/*
 * (Attack on Books, part A, findings 1 to 3; design.md section 7, "Which
 * second copy goes by itself".)  The rule that offers or files a book is
 * not the one that removes a file: a second copy goes by itself only when
 * Axis knows it to be a copy of a file of its book that it sees on its disk
 * now (the same SHA-256, or the same title, author and language, given by
 * the file itself, and not clearly longer).  In every doubt it waits.
 */

/* An EPUB of @title by Ann Example in @language (two letters). */
static GByteArray *
in_language(
	const gchar *title,
	const gchar *isbn,
	const gchar *language,
	gchar        fill
){
	GByteArray *epub = axis_test_books_epub(title, "Ann Example", isbn, NULL, 12000, fill);
	gchar *at = memmem(epub->data, epub->len, "<dc:language>en", strlen("<dc:language>en"));

	g_assert_nonnull(at);
	memcpy(at + strlen("<dc:language>"), language, 2);
	return epub;
}

/* A PDF of @fill, past 10 KiB: it says nothing of itself. */
static GByteArray *
a_pdf(gchar fill)
{
	static const gchar end[] = "\ntrailer <</Root 1 0 R>>\nstartxref\n0\n%%EOF\n";
	GByteArray *pdf = g_byte_array_new();
	g_autofree gchar *pad = g_strnfill(20000, fill);

	g_byte_array_append(pdf, (const guint8 *)"%PDF-1.4\n%", 10);
	g_byte_array_append(pdf, (const guint8 *)pad, 20000);
	g_byte_array_append(pdf, (const guint8 *)end, sizeof(end) - 1);
	return pdf;
}

/* @rel of the import folder is there, as it was put, and its row waits:
 * never "gone second_copy". */
static void
expect_kept(
	Fixture         *fx,
	const gchar     *rel,
	const GByteArray *bytes
){
	g_autofree gchar *path = inbox_path(fx, rel);
	g_auto(GStrv) parts = g_strsplit(rel, "'", -1);
	g_autofree gchar *quoted = g_strjoinv("''", parts);
	g_autofree gchar *state = state_of(fx, quoted);

	if (!same_bytes(path, bytes->data, bytes->len) || state == NULL || g_str_has_prefix(state, "gone") ||
	    g_str_has_prefix(state, "done"))
		g_error("%s: %s, and %s in the import folder", rel, state != NULL ? state : "no row", exists(path) ?
			"still" : "no longer");
}

/* Files that are not a second copy of "The Saltmere Ledger", by the same
 * author, put beside it one at a time: each waits, and none goes to the
 * recycle folder.  (The stand-in provider knows only the first book, so the
 * match takes each of them for it, as a provider does for a sequel, a part
 * or a companion it does not list.) */
static void
test_not_a_copy(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *title;
		const gchar *isbn;
		const gchar *language;
		const gchar *why;	/* what the card says, or %NULL for a file that waits otherwise */
	} drops[] = {
		{ "The Saltmere Ledger: Embers", NULL, "en", "its title is not the one of the file that Axis has" },
		{ "The Saltmere Ledger: Book Two", NULL, "en", "its title is not the one" },
		{ "The Saltmere Ledger (The Saltmere Ledger #2)", NULL, "en", "its title is not the one" },
		{ "The Saltmere Ledger (Saltmere Series Part 2 of 2)", NULL, "en", "its title is not the one" },
		{ "The Saltmere Ledger: The Graphic Novel", NULL, "en", NULL },
		{ "The Saltmere Ledger: The Official Companion", NULL, "en", "its title is not the one" },
		{ "The Saltmere Ledger: Recipes from the Harbour", NULL, "en", "its title is not the one" },
		{ "The Saltmere Ledger", NULL, "fr", "it is in another language than the file that Axis has" },
		{ "Le Registre de Saltmere", AXIS_TEST_BOOKS_EBOOK, "fr", NULL },
		{ "The Saltmere Ledger 2", NULL, "en", NULL },
		{ "The Saltmere Ledger, Book Two", NULL, "en", NULL },
		{ "The Saltmere Ledger II", NULL, "en", NULL },
		{ "The Saltmere Ledger (Volume 2)", NULL, "en", NULL },
		{ "The Saltmere Ledger Omnibus", NULL, "en", NULL },
		{ "The Saltmere Ledger (Sample)", NULL, "en", NULL },
	};
	g_autoptr(GByteArray) first = saltmere('a');
	g_autofree gchar *one = inbox_path(fx, "one.epub");
	guint i;

	put(one, first->data, first->len);
	settle(fx);
	expect_state(fx, "one.epub", "done");
	for (i = 0; i < G_N_ELEMENTS(drops); i++) {
		g_autoptr(GByteArray) epub = in_language(drops[i].title, drops[i].isbn, drops[i].language, (gchar)('b' + i));
		g_autofree gchar *name = g_strdup_printf("drop%02u.epub", i);
		g_autofree gchar *path = inbox_path(fx, name);
		g_autofree gchar *state = NULL;
		g_autofree gchar *text = NULL;

		put(path, epub->data, epub->len);
		settle(fx);
		run(fx);
		state = state_of(fx, name);
		text = q(fx, "SELECT coalesce(reason_text, '') FROM book_import_item WHERE path = '%s'", name);
		g_test_message("\"%s\" (%s): %s: %s", drops[i].title, drops[i].language, state, text);
		expect_kept(fx, name, epub);
		if (drops[i].why != NULL) {
			g_assert_cmpstr(state, ==, "duplicate has_file");
			g_assert_nonnull(strstr(text, "Axis does not move this file to the recycle folder by itself, since it does "
				"not know that it is a copy of that one: "));
			g_assert_nonnull(strstr(text, drops[i].why));
			g_assert_nonnull(strstr(text, "Select Force import to file it in place of the book's file"));
		}
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_removal"), ==, 0);
}

/* The real shapes of a second copy, which still go by themselves: the book's
 * file, then the copy. */
typedef enum
{
	SHAPE_MOBI,		/* the same title in EPUB and MOBI */
	SHAPE_ARTICLE,		/* "The Saltmere Ledger" beside "Saltmere Ledger" */
	SHAPE_LABEL,		/* "The Saltmere Ledger: A Novel" beside "The Saltmere Ledger" */
	SHAPE_RECORD_SUBTITLE,	/* the book's record has a subtitle that neither file gives */
	SHAPE_BOOK_TWO,		/* "The Saltmere Ledger: Book Two" beside the same */
	SHAPE_AUTHORS,		/* two authors in another order */
	SHAPE_SHORTER,		/* the copy is shorter than the book's file */
	SHAPE_SAME_BYTES,	/* a PDF, which says nothing, with the bytes of the book's file */
	SHAPE_LONGER,		/* (waits) the copy is clearly longer: the book's file may be a sample */
	SHAPE_PDF		/* (waits) a PDF beside an EPUB: it says nothing of itself */
} Shape;

static void
test_copy_goes(Fixture *fx, gconstpointer data)
{
	Shape shape = (Shape)GPOINTER_TO_INT(data);
	g_autoptr(GByteArray) book = NULL;
	g_autoptr(GByteArray) copy = NULL;
	const gchar *book_rel = "first/book.epub";
	const gchar *copy_rel = "later/copy.epub";
	gboolean goes = shape != SHAPE_LONGER && shape != SHAPE_PDF;
	g_autofree gchar *copy_path = NULL;
	g_autofree gchar *book_path = NULL;
	g_autofree gchar *text = NULL;

	switch (shape) {
	case SHAPE_MOBI:
		book = saltmere('a');
		copy = saltmere_mobi();
		copy_rel = "later/copy.mobi";
		break;
	case SHAPE_ARTICLE:
		book = axis_test_books_epub("Saltmere Ledger", "Ann Example", NULL, NULL, 12000, 'a');
		copy = saltmere('b');
		break;
	case SHAPE_LABEL:
		book = saltmere('a');
		copy = axis_test_books_epub("The Saltmere Ledger: A Novel", "Ann Example", NULL, NULL, 12000, 'b');
		break;
	case SHAPE_RECORD_SUBTITLE:
		book = saltmere('a');
		copy = saltmere('b');
		break;
	case SHAPE_BOOK_TWO:
		book = axis_test_books_epub("The Saltmere Ledger: Book Two", "Ann Example", NULL, NULL, 12000, 'a');
		copy = axis_test_books_epub("The Saltmere Ledger: Book Two", "Ann Example", NULL, NULL, 13000, 'b');
		break;
	case SHAPE_AUTHORS:
		book = axis_test_books_epub("A Quiet Orchard", "Bo Sample; Ann Example", NULL, NULL, 12000, 'a');
		copy = axis_test_books_epub("A Quiet Orchard", "Ann Example; Bo Sample", NULL, NULL, 12000, 'b');
		break;
	case SHAPE_SHORTER:
		book = three_novels("The Saltmere Ledger", 100);
		copy = three_novels("The Saltmere Ledger", 30);
		break;
	case SHAPE_LONGER:
		book = three_novels("The Saltmere Ledger", 30);
		copy = three_novels("The Saltmere Ledger", 100);
		break;
	case SHAPE_SAME_BYTES:
	case SHAPE_PDF:
	default:
		book = shape == SHAPE_PDF ? saltmere('a') : a_pdf('a');
		copy = a_pdf('a');
		book_rel = shape == SHAPE_PDF ? "Ann Example/The Saltmere Ledger/book.epub" :
			"Ann Example/The Saltmere Ledger/The Saltmere Ledger.pdf";
		copy_rel = "Ann Example - The Saltmere Ledger/The Saltmere Ledger.pdf";
		break;
	}
	book_path = inbox_path(fx, book_rel);
	copy_path = inbox_path(fx, copy_rel);
	put(book_path, book->data, book->len);
	settle(fx);
	expect_state(fx, book_rel, "done");
	if (shape == SHAPE_RECORD_SUBTITLE)
		axis_test_db_exec(fx->t->db, "UPDATE meta_title SET subtitle = 'An Account of the Harbour'"
			" WHERE id = (SELECT title_id FROM book)");
	put(copy_path, copy->data, copy->len);
	settle(fx);
	run(fx);
	text = q(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '')"
		" FROM book_import_item WHERE path = '%s'", copy_rel);
	g_test_message("%s", text);
	if (goes) {
		expect_state(fx, copy_rel, "gone second_copy");
		g_assert_true(same_bytes(in_recycle(fx, copy_rel), copy->data, copy->len));
		g_assert_false(exists(copy_path));
	} else {
		expect_kept(fx, copy_rel, copy);
		g_assert_nonnull(strstr(text, shape == SHAPE_LONGER ? "it is clearly longer than the file that Axis has, which "
			"may be a sample or cut short" : "it does not give a title and an author of its own, inside it"));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);
}

/* (Finding 2.)  The book's file is not on its disk, though the library's
 * index still lists it: taken away by hand since the last scan, moved into
 * the import folder itself, its library folder away, or its disk dead.  The
 * copy put into the import folder may be the only one there is: it waits,
 * its card names the file that Axis cannot see and says to scan the library,
 * and the run does not take it up again before a file of the book changes in
 * the index or an hour passes.  Once a scan finds the book's file gone, the
 * copy is filed as the book's file. */
typedef enum
{
	UNSEEN_REMOVED,		/* a person's rm */
	UNSEEN_MOVED_IN,	/* the library's own file moved into the import folder */
	UNSEEN_FOLDER_AWAY,	/* the Books folder renamed */
	UNSEEN_DISK_DEAD	/* the book's disk gone for good; the import folder files elsewhere now */
} Unseen;

static void
test_copy_unseen(Fixture *fx, gconstpointer data)
{
	Unseen how = (Unseen)GPOINTER_TO_INT(data);
	g_autoptr(GByteArray) first = saltmere('a');
	g_autoptr(GByteArray) second = saltmere('b');
	g_autofree gchar *one = inbox_path(fx, "one.epub");
	g_autofree gchar *copy_rel = g_strdup(how == UNSEEN_MOVED_IN ? "again/saltmere.epub" : "backup/saltmere.epub");
	g_autofree gchar *copy = inbox_path(fx, copy_rel);
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *text = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *disk2 = NULL;
	const GByteArray *put_in = how == UNSEEN_MOVED_IN ? first : second;

	if (how == UNSEEN_DISK_DEAD) {
		gint64 volume2;
		gint64 shelf2;

		disk2 = axis_test_library_disk(fx->t, "disk2");
		volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
		shelf2 = axis_test_library_add_root(fx->t, volume2, disk2, "shelf", AXIS_MEDIA_BOOKS);
		g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
		files_into(fx, shelf2);
		g_free(filed);
		filed = g_build_filename(disk2, "shelf", FILED, NULL);
	}
	put(one, first->data, first->len);
	settle(fx);
	g_assert_true(same_bytes(filed, first->data, first->len));
	switch (how) {
	case UNSEEN_REMOVED:
		g_assert_cmpint(g_unlink(filed), ==, 0);
		put(copy, second->data, second->len);
		break;
	case UNSEEN_MOVED_IN: {
		g_autofree gchar *dir = g_path_get_dirname(copy);

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_cmpint(g_rename(filed, copy), ==, 0);
		break;
	}
	case UNSEEN_FOLDER_AWAY: {
		g_autofree gchar *shelf = shelf_path(fx, "");
		g_autofree gchar *away = g_build_filename(fx->disk, "books.away", NULL);

		g_assert_cmpint(g_rename(shelf, away), ==, 0);
		put(copy, second->data, second->len);
		break;
	}
	case UNSEEN_DISK_DEAD:
	default: {
		g_autofree gchar *dead = g_strconcat(disk2, ".dead", NULL);

		g_assert_cmpint(g_rename(disk2, dead), ==, 0);
		(void)axis_storage_check_all(fx->t->storage, NULL, NULL);
		files_into(fx, fx->shelf);
		/* (files_into() switches the clean-up off; it is on by default.) */
		axis_test_db_exec(fx->t->db, "UPDATE book_import_folder SET cleanup = true");
		put(copy, second->data, second->len);
		break;
	}
	}
	settle(fx);
	run(fx);
	expect_kept(fx, copy_rel, put_in);
	expect_state(fx, copy_rel, "duplicate has_file");
	text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = '%s'", copy_rel);
	g_test_message("%s", text);
	{
		g_autofree gchar *names = g_strdup_printf("This book has a file in the library's index, %s: Ann Example/The "
			"Saltmere Ledger/The Saltmere Ledger - Ann Example.epub (EPUB, ", how == UNSEEN_DISK_DEAD ? "shelf" :
			"books");
		g_autofree gchar *scan = g_strdup_printf("So this file may be the only copy of the book there is, and Axis "
			"does not move it to the recycle folder. Scan the library folder %s, then try again: Axis looks at this "
			"file again by itself once the library's files change, and in an hour.", how == UNSEEN_DISK_DEAD ?
			"shelf" : "books");

		g_assert_nonnull(strstr(text, names));
		g_assert_nonnull(strstr(text, "but Axis cannot see it on its disk now: "));
		g_assert_nonnull(strstr(text, how == UNSEEN_DISK_DEAD ? "Disk two" : "it is not there"));
		g_assert_nonnull(strstr(text, scan));
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	/* Not taken up again by itself meanwhile. */
	before = q(fx, "SELECT updated_at FROM book_import_item WHERE path = '%s'", copy_rel);
	later(fx, 600);
	run(fx);
	again = q(fx, "SELECT updated_at FROM book_import_item WHERE path = '%s'", copy_rel);
	g_assert_cmpstr(before, ==, again);
	/* An hour on: looked at again, and it still waits. */
	later(fx, 3600);
	run(fx);
	g_free(again);
	again = q(fx, "SELECT updated_at FROM book_import_item WHERE path = '%s'", copy_rel);
	g_assert_cmpstr(before, !=, again);
	expect_kept(fx, copy_rel, put_in);
	if (how != UNSEEN_REMOVED)
		return;
	/* The library scanned: the book's file is gone, and the copy is the
	 * book's file now. */
	{
		g_autoptr(AxisScanResult) one_scan = axis_test_library_scan(fx->t, fx->shelf);
		g_autoptr(AxisScanResult) two_scan = axis_test_library_scan(fx->t, fx->shelf);
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file WHERE state = 'present' AND rel_path LIKE '%.epub'"), ==,
		0);
	run(fx);
	later(fx, 130);
	run(fx);
	expect_state(fx, copy_rel, "done");
	g_assert_true(same_bytes(filed, second->data, second->len));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
}

/* (Finding 1, b and c.)  Files that say nothing of themselves (PDFs) in the
 * folder of a book, which its folders' names alone would make that book: a
 * map, errata, a guide or a part of it waits, and is never taken for a second
 * copy; of two that fit the book alike, neither is filed; one alone is
 * filed. */
static void
test_says_nothing(Fixture *fx, gconstpointer data)
{
	static const gchar *const beside[] = {
		"Ann Example/The Saltmere Ledger/maps.pdf",
		"Ann Example/The Saltmere Ledger/errata.pdf",
		"Ann Example/The Saltmere Ledger/The Saltmere Ledger - Maps.pdf",
		"Ann Example/The Saltmere Ledger/Workbook/exercises.pdf",
		"Ann Example/The Saltmere Ledger/Ann Example - The Saltmere Ledger (Teacher's Guide).pdf",
		"Ann Example - The Saltmere Ledger/interview with the author.pdf",
		"The Saltmere Ledger - reading group questions.pdf",
	};
	g_autoptr(GByteArray) epub = saltmere('a');
	g_autofree gchar *one = inbox_path(fx, "Ann Example/The Saltmere Ledger/The Saltmere Ledger.epub");
	guint i;

	put(one, epub->data, epub->len);
	for (i = 0; i < G_N_ELEMENTS(beside); i++) {
		g_autoptr(GByteArray) pdf = a_pdf((gchar)('b' + i));
		g_autofree gchar *path = inbox_path(fx, beside[i]);

		put(path, pdf->data, pdf->len);
	}
	for (i = 0; i < 4; i++)
		settle(fx);
	expect_state(fx, "Ann Example/The Saltmere Ledger/The Saltmere Ledger.epub", "done");
	for (i = 0; i < G_N_ELEMENTS(beside); i++) {
		g_autoptr(GByteArray) pdf = a_pdf((gchar)('b' + i));
		g_auto(GStrv) parts = g_strsplit(beside[i], "'", -1);
		g_autofree gchar *quoted = g_strjoinv("''", parts);
		g_autofree gchar *state = state_of(fx, quoted);

		g_test_message("%-90s %s", beside[i], state);
		expect_kept(fx, beside[i], pdf);
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);
}

/* A book that is PDF only, in its folder: with a map beside it, the book is
 * filed and the map waits; in two parts, neither is filed and both say why;
 * alone, it is filed. */
static void
test_pdf_folder(Fixture *fx, gconstpointer data)
{
	gint which = GPOINTER_TO_INT(data);
	const gchar *book = which == 1 ? "Ann Example/The Saltmere Ledger/The Saltmere Ledger, part 1.pdf" :
		"Ann Example/The Saltmere Ledger/The Saltmere Ledger.pdf";
	const gchar *extra = which == 0 ? "Ann Example/The Saltmere Ledger/Map of Saltmere.pdf" : which == 1 ?
		"Ann Example/The Saltmere Ledger/The Saltmere Ledger, part 2.pdf" : NULL;
	g_autoptr(GByteArray) real = a_pdf('B');
	g_autoptr(GByteArray) other = a_pdf('m');
	g_autofree gchar *a = inbox_path(fx, book);
	g_autofree gchar *filed = shelf_path(fx, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.pdf");
	guint i;

	put(a, real->data, real->len);
	if (extra != NULL) {
		g_autofree gchar *b = inbox_path(fx, extra);

		put(b, other->data, other->len);
	}
	for (i = 0; i < 3; i++)
		settle(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	switch (which) {
	case 0:
		expect_state(fx, book, "done");
		g_assert_true(same_bytes(filed, real->data, real->len));
		expect_kept(fx, extra, other);
		expect_state(fx, extra, "waiting folder_differs");
		expect_in(fx, "its name says that it is something else than \"The Saltmere Ledger\" by Ann Example, which its "
			"folders name", "SELECT reason_text FROM book_import_item WHERE path = '%s'", extra);
		break;
	case 1: {
		g_autofree gchar *one_text = q(fx, "SELECT reason_text FROM book_import_item WHERE path = '%s'", book);

		g_test_message("%s", one_text);
		expect_kept(fx, book, real);
		expect_kept(fx, extra, other);
		expect_state(fx, book, "waiting folder_alike");
		expect_state(fx, extra, "waiting folder_alike");
		g_assert_false(exists(filed));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
		g_assert_nonnull(strstr(one_text, "This file and The Saltmere Ledger, part 2.pdf, in the same folder, give no "
			"title of their own, and the folder's names fit them all to The Saltmere Ledger by Ann Example: Axis cannot "
			"tell which of them is the book (a map or a guide beside it, or a book in parts, say), so it files none of "
			"them. Choose the book for the file that is it, and delete or dismiss the other."));
		/* The book offered, and chosen: filed, the other part waits. */
		g_assert_cmpint(n(fx, "SELECT jsonb_array_length(candidates) FROM book_import_item WHERE path = '"
			"Ann Example/The Saltmere Ledger/The Saltmere Ledger, part 1.pdf'"), ==, 1);
		{
			g_autoptr(GError) error = NULL;
			gint64 title_id = n(fx, "SELECT (candidates->0->>'t')::bigint FROM book_import_item WHERE path = '"
				"Ann Example/The Saltmere Ledger/The Saltmere Ledger, part 1.pdf'");

			g_assert_true(axis_books_import_item_choose(fx->books, item_of(fx, book), title_id, "root", &error));
			g_assert_no_error(error);
		}
		run(fx);
		expect_state(fx, book, "done");
		expect_state(fx, extra, "waiting folder_alike");
		break;
	}
	default:
		expect_state(fx, book, "done");
		g_assert_true(same_bytes(filed, real->data, real->len));
		break;
	}
}

/* (Finding 3.)  An omnibus whose list of editions also names the ISBN of
 * the novel in it (a librarian's slip, or an ISBN that a publisher used
 * twice): two works of one provider are never one by an ISBN, so the novel
 * keeps its record and its file, and the omnibus is a book of its own. */
#define OMNI_KEY  "OL9300001W"
#define OMNI_ISBN "9780000000033"

static void
omni_handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	const gchar *asked = request->query != NULL ? request->query : "";
	const gchar *file = NULL;
	gchar *text = NULL;
	gsize length = 0;

	(void)user_data;
	if (strcmp(request->path, "/search.json") != 0) {
		answer->status = 404;
		return;
	}
	if (strstr(asked, OMNI_KEY) != NULL)
		text = g_strdup("{\"numFound\": 1, \"docs\": [{\"key\": \"/works/" OMNI_KEY "\", \"author_name\": [\"Ann Example\"],"
			" \"author_key\": [\"OL9000001A\"], \"first_publish_year\": 2022}]}");
	else if (strstr(asked, "q=key:/works/OL9000001W") != NULL)
		file = "tests/fixtures/openlibrary/people-OL9000001W.json";
	else
		file = "tests/fixtures/openlibrary/search-works.json";
	if (file != NULL)
		g_assert_true(g_file_get_contents(file, &text, &length, NULL));
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new_take(text, strlen(text));
}

static void
ol_route(
	Fixture     *fx,
	const gchar *path,
	const gchar *text
){
	g_autoptr(GBytes) bytes = g_bytes_new(text, strlen(text));

	axis_test_plex_route_full(fx->ol->api, path, 200, "application/json", bytes, NULL);
}

static void
test_shared_isbn(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) novel = axis_test_books_epub("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK,
		NULL, 12000, 'n');
	g_autoptr(GByteArray) omnibus = axis_test_books_epub("The Saltmere Omnibus", "Ann Example", OMNI_ISBN, NULL, 30000,
		'o');
	g_autofree gchar *one = inbox_path(fx, "novel.epub");
	g_autofree gchar *two = inbox_path(fx, "omnibus.epub");
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	axis_test_plex_set_handler(fx->ol->api, omni_handle, NULL);
	ol_route(fx, "/isbn/" OMNI_ISBN ".json", "{\"key\": \"/books/OL9300101M\", \"title\": \"The Saltmere Omnibus\","
		" \"works\": [{\"key\": \"/works/" OMNI_KEY "\"}], \"isbn_13\": [\"" OMNI_ISBN "\"]}");
	ol_route(fx, "/works/" OMNI_KEY ".json", "{\"key\": \"/works/" OMNI_KEY "\", \"title\": \"The Saltmere Omnibus\","
		" \"authors\": [{\"author\": {\"key\": \"/authors/OL9000001A\"}}], \"type\": {\"key\": \"/type/work\"}}");
	ol_route(fx, "/works/" OMNI_KEY "/editions.json", "{\"size\": 2, \"entries\": [{\"key\": \"/books/OL9300101M\","
		" \"title\": \"The Saltmere Omnibus\", \"isbn_13\": [\"" OMNI_ISBN "\"]}, {\"key\": \"/books/OL9300102M\","
		" \"title\": \"The Saltmere Omnibus\", \"isbn_13\": [\"" AXIS_TEST_BOOKS_PAPERBACK "\"]}]}");
	put(one, novel->data, novel->len);
	settle(fx);
	expect_state(fx, "novel.epub", "done");
	before = q(fx, "SELECT title || ' ' || provider_id FROM meta_title WHERE id = (SELECT title_id FROM book"
		" ORDER BY id LIMIT 1)");
	put(two, omnibus->data, omnibus->len);
	settle(fx);
	settle(fx);
	after = q(fx, "SELECT title || ' ' || provider_id FROM meta_title WHERE id = (SELECT title_id FROM book"
		" ORDER BY id LIMIT 1)");
	g_test_message("the first book was \"%s\" and is \"%s\"", before, after);
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpstr(before, ==, "The Saltmere Ledger OL9000001W");
	expect_state(fx, "omnibus.epub", "done");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
}

/* ── The adversarial check, part C (section 12) ─────────────────── */

/* The inode and change time of @path, as one text. */
static gchar *
inode_and_ctime(const gchar *path)
{
	struct stat st;

	g_assert_cmpint(g_lstat(path, &st), ==, 0);
	return g_strdup_printf("%" G_GUINT64_FORMAT " %" G_GINT64_FORMAT ".%09ld", (guint64)st.st_ino,
		(gint64)st.st_ctim.tv_sec, (long)st.st_ctim.tv_nsec);
}

/* Part C, finding 1: a file whose book's name is taken in the Books folder
 * (a file put there by hand since the last scan), or whose Books folder
 * cannot be written, waits for a person as it is.  It was claimed, named
 * back (which changed its change time), seen as changed by the next look,
 * settled and claimed again, for ever, and its reason was on the page a
 * third of the time.  Now a taken name moves nothing at all (@data 0); a
 * Books folder that refuses the book's folder gives the file back once, and
 * the row keeps the change time that the give-back made (@data 1).  Ten
 * runs a minute apart change neither the row nor the file, and Try the
 * import again files it once the cause is gone. */
static void
test_waits_as_it_is(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) epub = saltmere('W');
	gboolean unwritable = GPOINTER_TO_INT(data) == 1;
	const gchar *want = unwritable ? "waiting dest_unwritable" : "waiting name_taken";
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *shelf = g_build_filename(fx->disk, SHELF, NULL);
	g_autofree gchar *before = NULL;
	g_autofree gchar *row = NULL;
	guint warned;
	guint i;

	if (unwritable) {
		if (geteuid() == 0) {
			g_test_skip("root writes to any folder");
			return;
		}
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*no folder for*");
		g_assert_cmpint(g_mkdir_with_parents(shelf, 0755), ==, 0);
		g_assert_cmpint(g_chmod(shelf, 0555), ==, 0);
	} else {
		put(filed, (const guint8 *)"a person's own file", 19);
	}
	put(dropped, epub->data, epub->len);
	if (!unwritable)
		before = inode_and_ctime(dropped);
	settle(fx);
	expect_state(fx, "saltmere.epub", want);
	expect_text(fx, "saltmere.epub", unwritable ? "Axis could not make the book's folder Ann Example/The Saltmere Ledger"
		: "A file named The Saltmere Ledger - Ann Example.epub is in the folder");
	expect_text(fx, "saltmere.epub", "select " AXIS_BOOKS_IMPORT_TRY_LABEL ".");
	/* (A refused folder: given back once, which is the change time kept.) */
	if (unwritable)
		before = inode_and_ctime(dropped);
	row = q(fx, "SELECT inode || ' ' || ctime_ns || ' ' || id FROM book_import_item WHERE path = 'saltmere.epub'");
	warned = axis_test_log_count(G_LOG_LEVEL_WARNING, "*no folder for*");
	g_assert_cmpuint(warned, ==, unwritable ? 1 : 0);
	for (i = 0; i < 10; i++) {
		g_autofree gchar *now = NULL;

		later(fx, 60);
		run(fx);
		expect_state(fx, "saltmere.epub", want);
		now = inode_and_ctime(dropped);
		g_assert_cmpstr(now, ==, before);
		expect_q(fx, row, "SELECT inode || ' ' || ctime_ns || ' ' || id FROM book_import_item"
			" WHERE path = 'saltmere.epub'");
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*no folder for*"), ==, warned);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_import_item"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	g_assert_true(same_bytes(dropped, epub->data, epub->len));
	if (unwritable)
		g_assert_cmpint(g_chmod(shelf, 0755), ==, 0);
	else
		g_assert_cmpint(g_unlink(filed), ==, 0);
	g_assert_true(axis_books_import_item_retry(fx->books, item_of(fx, "saltmere.epub"), "root", &error));
	g_assert_no_error(error);
	run(fx);
	expect_state(fx, "saltmere.epub", "done");
	g_assert_true(same_bytes(filed, epub->data, epub->len));
}

/* Part C, finding 2: on a disk that ignores case (the write layer's
 * stand-in for one), the book's folders are there already in other letters,
 * made by a person or by another tool.  The file goes into them, and the
 * index records their names as the disk lists them: two scans later the
 * book's file is the one row of the Books folder, present.  (Recorded as
 * asked, the first scan added a second row for the same file, the book's
 * own row was suspected from the second on, and the book was searched for
 * again as having no file.) */
static void
test_folder_in_other_letters(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('L');
	g_autofree gchar *theirs = shelf_path(fx, "ann example/the saltmere ledger");
	g_autofree gchar *filed = shelf_path(fx, "ann example/the saltmere ledger/The Saltmere Ledger - Ann Example.epub");
	g_autofree gchar *dropped = inbox_path(fx, "saltmere.epub");
	guint i;

	g_assert_cmpint(g_mkdir_with_parents(theirs, 0755), ==, 0);
	put(dropped, epub->data, epub->len);
	axis_volume_write_test_fold_case(TRUE);
	settle(fx);
	axis_volume_write_test_fold_case(FALSE);
	expect_state(fx, "saltmere.epub", "done");
	g_assert_true(same_bytes(filed, epub->data, epub->len));
	expect_q(fx, "ann example/the saltmere ledger/The Saltmere Ledger - Ann Example.epub", "SELECT lf.rel_path"
		" FROM book_file f JOIN library_file lf ON lf.id = f.file_id");
	expect_q(fx, "ann example/the saltmere ledger", "SELECT dest_dir FROM import");
	for (i = 0; i < 2; i++)
		axis_scan_result_free(axis_test_library_scan(fx->t, fx->shelf));
	expect_q(fx, "1", "SELECT count(*) FROM library_file WHERE root_id = %" G_GINT64_FORMAT, fx->shelf);
	expect_q(fx, "present", "SELECT lf.state FROM book_file f JOIN library_file lf ON lf.id = f.file_id");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/books/import-folder/filed", Fixture, NULL, test_filed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cover", Fixture, NULL, test_cover);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/still-being-copied", Fixture, NULL, test_still_being_copied);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/change-time", Fixture, NULL, test_change_time);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/write-lease", Fixture, NULL, test_write_lease);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/names-passed-by", Fixture, NULL, test_names_passed_by);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/changed-after-read", Fixture, NULL, test_changed_after_read);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cut-short", Fixture, NULL, test_cut_short);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/mobi", Fixture, NULL, test_mobi);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/second-file", Fixture, NULL, test_second_file);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/locked-or-broken", Fixture, NULL, test_locked_or_broken);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/folders-stay", Fixture, NULL, test_folders_stay);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/replaced-during-move", Fixture, NULL, test_replaced_during_move);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/links-not-followed", Fixture, NULL, test_links_not_followed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/archive-left", Fixture, NULL, test_archive_left);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/other-disk", Fixture, NULL, test_other_disk);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/provider-down", Fixture, NULL, test_provider_down);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/provider-unreadable", Fixture, NULL, test_provider_unreadable);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/add-books-off", Fixture, NULL, test_add_books_off);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/read-only", Fixture, NULL, test_read_only);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/restart-in-each-state", Fixture, NULL, test_restart_in_each_state);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/restart-placed", Fixture, NULL, test_restart_placed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/bounds", Fixture, NULL, test_bounds);
	AXIS_TEST_ADD_DB_CASE("/storage/import-folder/kind-refused", Fixture, NULL, test_kind_refused);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/folder-names-differ", Fixture, NULL, test_folder_names_differ);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/isbn-differs", Fixture, NULL, test_isbn_differs);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/named-by-file", Fixture, NULL, test_named_by_file);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/newer-rules", Fixture, NULL, test_newer_rules);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/cannot-move", Fixture, NULL, test_cannot_move);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/claim-held", Fixture, NULL, test_claim_held);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/cursor-order", Fixture, NULL, test_cursor_order);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/one-fails", Fixture, NULL, test_one_fails);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/budget", Fixture, NULL, test_budget);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/dismissed-meanwhile", Fixture, NULL, test_dismissed_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/copy-kept", Fixture, NULL, test_copy_kept);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/partial-copy", Fixture, NULL, test_partial_copy);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review/notice-groups", Fixture, NULL, test_notice_groups);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/choose-during-identify", Fixture, NULL,
		test_choose_during_identify);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/choose-provider-down", Fixture, NULL,
		test_choose_provider_down);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/remove-volume-refused", Fixture, NULL,
		test_remove_volume_refused);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/held-text-kept", Fixture, NULL, test_held_text_kept);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/whole-copy-kept", Fixture, NULL, test_whole_copy_kept);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/old-destination-partial", Fixture, NULL,
		test_old_destination_partial);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/same-bytes-other-file", Fixture, NULL,
		test_same_bytes_other_file);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/review2/not-flushed-saved", Fixture, NULL, test_not_flushed_saved);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/best-format", Fixture, NULL, test_best_format);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/later-copy-never-replaces", Fixture, NULL,
		test_later_copy_never_replaces);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/leftovers-and-parents", Fixture, NULL,
		test_leftovers_and_parents);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/waiting-keeps-folder", Fixture, NULL,
		test_waiting_keeps_folder);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/unknown-and-archive-stay", Fixture, NULL,
		test_unknown_and_archive_stay);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/changed-copy-left", Fixture, NULL, test_changed_copy_left);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/replaced-while-removed", Fixture, NULL,
		test_replaced_while_removed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/restart", Fixture, NULL, test_restart_in_cleanup);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/recycled-emptied", Fixture, NULL, test_recycled_emptied);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/off", Fixture, NULL, test_cleanup_off);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup/delete-refused", Fixture, NULL, test_delete_refused);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/delete-what-was-shown", Fixture, NULL,
		test_delete_what_was_shown);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/being-written-holds", Fixture, NULL,
		test_being_written_holds);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/best-format-waits-for-settling", Fixture, NULL,
		test_best_format_waits_for_settling);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/best-format-waits-for-stop", Fixture, NULL,
		test_best_format_waits_for_stop);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/apple-double", Fixture, NULL, test_apple_double);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/empty-folders", Fixture, NULL, test_empty_folders);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/waiting-removed-by-hand", Fixture, NULL,
		test_waiting_removed_by_hand);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/book-copied-in-meanwhile", Fixture, NULL,
		test_book_copied_in_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/delete-while-removed", Fixture, NULL,
		test_delete_while_removed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/choose-kept", Fixture, NULL,
		test_choose_kept_during_cleanup);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/removal-records-kept", Fixture, NULL,
		test_removal_records_kept);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/cleanup-review/old-copy-judged-again", Fixture, NULL,
		test_old_copy_judged_again);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/other-name", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_replaces);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/other-disk", Fixture, GINT_TO_POINTER(FORCE_OTHER_DISK),
		test_force_replaces);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/same-name", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_replaces);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/same-name-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_replaces);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/stop-other-name", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_stop);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/stop-other-disk", Fixture, GINT_TO_POINTER(FORCE_OTHER_DISK),
		test_force_stop);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/stop-same-name", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_stop);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/stop-same-name-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_stop);
	/* (The old file at the name has the new one's SHA-256, and is not taken
	 * for the copy.) */
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/stop-same-bytes-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_BYTES_COPY), test_force_stop);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/changed-other-name", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_stop_changed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/changed-other-disk", Fixture, GINT_TO_POINTER(FORCE_OTHER_DISK),
		test_force_stop_changed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/changed-same-name", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_stop_changed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/changed-same-name-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_stop_changed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/outdated", Fixture, NULL, test_force_outdated);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/word-ends", Fixture, NULL, test_force_word_ends);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/old-later", Fixture, NULL, test_force_old_later);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/old-changed-stays", Fixture, NULL, test_force_old_left);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/new-gone-old-stays", Fixture, GINT_TO_POINTER(1),
		test_force_old_left);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/moved-then-new-gone", Fixture, NULL,
		test_force_moved_then_new_gone);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/no-second-name", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_no_second_name);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/no-second-name-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_no_second_name);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/emptied-meanwhile", Fixture, NULL,
		test_force_emptied_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/several-files", Fixture, NULL, test_force_several);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/linked-elsewhere", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_linked_elsewhere);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/linked-elsewhere-same-name", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME), test_force_linked_elsewhere);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/plugin-denies", Fixture, "replace.before=deny",
		test_force_plugin);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/plugin-cannot-say", Fixture, "replace.before=segv",
		test_force_plugin);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/put-back", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_put_back);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/put-back-same-name", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_put_back);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/what-hangs-on-it", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_what_hangs);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/what-hangs-on-the-name", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME), test_force_what_hangs);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/with-cleanup", Fixture, NULL, test_force_with_cleanup);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/not-a-copy", Fixture, NULL, test_not_a_copy);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/mobi", Fixture, GINT_TO_POINTER(SHAPE_MOBI), test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/article", Fixture, GINT_TO_POINTER(SHAPE_ARTICLE),
		test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/label", Fixture, GINT_TO_POINTER(SHAPE_LABEL), test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/record-subtitle", Fixture,
		GINT_TO_POINTER(SHAPE_RECORD_SUBTITLE), test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/book-two", Fixture, GINT_TO_POINTER(SHAPE_BOOK_TWO),
		test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/authors", Fixture, GINT_TO_POINTER(SHAPE_AUTHORS),
		test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/shorter", Fixture, GINT_TO_POINTER(SHAPE_SHORTER),
		test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/goes/same-bytes", Fixture, GINT_TO_POINTER(SHAPE_SAME_BYTES),
		test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/waits/longer", Fixture, GINT_TO_POINTER(SHAPE_LONGER),
		test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/waits/pdf", Fixture, GINT_TO_POINTER(SHAPE_PDF), test_copy_goes);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/unseen/removed", Fixture, GINT_TO_POINTER(UNSEEN_REMOVED),
		test_copy_unseen);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/unseen/moved-in", Fixture, GINT_TO_POINTER(UNSEEN_MOVED_IN),
		test_copy_unseen);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/unseen/folder-away", Fixture, GINT_TO_POINTER(UNSEEN_FOLDER_AWAY),
		test_copy_unseen);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/copy/unseen/disk-dead", Fixture, GINT_TO_POINTER(UNSEEN_DISK_DEAD),
		test_copy_unseen);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/says-nothing/beside", Fixture, NULL, test_says_nothing);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/says-nothing/map", Fixture, GINT_TO_POINTER(0), test_pdf_folder);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/says-nothing/parts", Fixture, GINT_TO_POINTER(1), test_pdf_folder);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/says-nothing/alone", Fixture, GINT_TO_POINTER(2), test_pdf_folder);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/shared-isbn", Fixture, NULL, test_shared_isbn);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/waits-as-it-is/name-taken", Fixture, GINT_TO_POINTER(0),
		test_waits_as_it_is);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/waits-as-it-is/folder-unwritable", Fixture, GINT_TO_POINTER(1),
		test_waits_as_it_is);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/folder-in-other-letters", Fixture, NULL, test_folder_in_other_letters);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/worse-and-none", Fixture, NULL, test_force_worse_and_none);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/retention", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_retention);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/retention-same-name", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME), test_force_retention);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/folder-unreadable", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_folder_away);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/folder-unreadable-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_folder_away);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/folder-renamed", Fixture,
		GINT_TO_POINTER(100 + FORCE_SAME_NAME), test_force_folder_away);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/folder-renamed-copy", Fixture,
		GINT_TO_POINTER(100 + FORCE_SAME_NAME_COPY), test_force_folder_away);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/place-away", Fixture, NULL, test_force_place_away);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/folder-refuses", Fixture, NULL, test_force_folder_refuses);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/temporary-stays", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_temporary_stays);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/temporary-stays-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_temporary_stays);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/nothing-removed", Fixture, "same", test_force_nothing_removed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/nothing-removed-other-name", Fixture, "other",
		test_force_nothing_removed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/neither-has-the-name", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_neither);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/neither-has-the-name-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_neither);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/unseen", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_unseen);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/unseen-copy", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME_COPY),
		test_force_unseen);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/given-back", Fixture, NULL, test_force_given_back);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/old-gone", Fixture, NULL, test_force_old_gone);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/second-name-left", Fixture, NULL, test_force_second_name_left);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/own-file", Fixture, NULL, test_force_own_file);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/flush-same-name", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_flush);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/flush-same-name-copy", Fixture,
		GINT_TO_POINTER(FORCE_SAME_NAME_COPY), test_force_flush);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/flush-other-name", Fixture, GINT_TO_POINTER(FORCE_OTHER_NAME),
		test_force_flush);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/book-changed", Fixture, GINT_TO_POINTER(FORCE_SAME_NAME),
		test_force_book_changed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/book-changed-other-name", Fixture,
		GINT_TO_POINTER(FORCE_OTHER_NAME), test_force_book_changed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/edited-during-copy", Fixture, NULL,
		test_force_edited_during_copy);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/before-the-claim", Fixture, NULL, test_force_before_the_claim);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/new-unlinked", Fixture, NULL, test_force_new_unlinked);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/database-fails", Fixture, NULL, test_force_database_fails);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/waits-for-no-better", Fixture, NULL, test_force_waits_for_none);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/waits-for-none-beside", Fixture, GINT_TO_POINTER(1),
		test_force_waits_for_none);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/other-in-recycle", Fixture, NULL, test_force_other_in_recycle);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/others-go", Fixture, GINT_TO_POINTER(1), test_force_others);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/others-stay", Fixture, GINT_TO_POINTER(0), test_force_others);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/emptied-with-another-link", Fixture, GINT_TO_POINTER(1),
		test_force_emptied_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/force/emptied-in-the-run", Fixture, GINT_TO_POINTER(2),
		test_force_emptied_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/card/length-and-contents", Fixture, NULL, test_length_and_contents);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/card/blank-parts", Fixture, NULL, test_blank_parts);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/prc/filed-or-passed-by", Fixture, NULL, test_prc);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/prc/beside-a-book", Fixture, NULL, test_prc_beside);
	return g_test_run();
}
