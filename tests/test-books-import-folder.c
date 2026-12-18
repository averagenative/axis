/*
 * test-books-import-folder.c - the import folder of Books with a real
 * database: files put into it, settled, checked, identified and filed, or
 * left where they are for a person
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, stage 3, tasks 5.20 to 5.36, 5.40 and 5.41 (the page's,
 * 5.37 to 5.39, are in test-web-books.c, and the kind's refusals, 5.42, in
 * test-storage.c).  Open Library is a stand-in on loopback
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
#include "axis-test-library.h"
#include "axis-test-storage.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "import/axis-import.h"
#include "import/axis-import-watch.h"
#include "library/axis-library.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-import-folder.h"
#include "storage/axis-storage.h"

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
	axis_test_log_init();
	axis_test_log_reset();
	axis_books_import_folder_test_clock(0);
	axis_books_import_folder_test_hook(NULL, NULL);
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
 * rename; the folder it was in stays, and the import's record, the book's
 * file and its history say so. */
static void
test_filed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('a');
	g_autofree gchar *dropped = inbox_path(fx, "Ann Example/saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *folder = inbox_path(fx, "Ann Example");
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
	/* Folders stay. */
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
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

/* 5.28: A second file of a book is left where it is, and listed as its
 * book's duplicate: of two files of one book the first by name is filed. */
static void
test_second_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) first = saltmere('i');
	g_autoptr(GByteArray) second = saltmere('j');
	g_autofree gchar *a = inbox_path(fx, "a/saltmere.epub");
	g_autofree gchar *b = inbox_path(fx, "b/saltmere.epub");
	g_autofree gchar *filed = shelf_path(fx, FILED);
	g_autofree gchar *text = NULL;
	g_autoptr(GPtrArray) items = NULL;
	gint64 id;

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
	g_assert_nonnull(strstr(text, ": " FILED "), and Axis gives a book one file and never replaces it."));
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
	/* Again later: still left, never replacing the book's file. */
	later(fx, 600);
	run(fx);
	g_assert_true(exists(b));
	g_assert_true(same_bytes(filed, first->data, first->len));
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
	items = notices(fx);
	g_assert_cmpuint(items->len, ==, 4);
}

/* 5.30: Folders stay: the folders a file was in, emptied, and an empty
 * folder are left as they are, and nothing else in the folder changes. */
static void
test_folders_stay(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = saltmere('l');
	g_autofree gchar *dropped = inbox_path(fx, "Deep/Er/saltmere.epub");
	g_autofree gchar *deep = inbox_path(fx, "Deep/Er");
	g_autofree gchar *empty = inbox_path(fx, "Empty");
	g_autofree gchar *cover = inbox_path(fx, "Deep/cover.jpg");
	g_autofree gchar *opf = inbox_path(fx, "Deep/metadata.opf");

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
	later(fx, 600);
	run(fx);
	g_assert_true(g_file_test(deep, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(empty, G_FILE_TEST_IS_DIR));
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
		" waiting_since, seen_pass) SELECT r.id, r.volume_id, 'waits-' || g, 'book', 'epub', 'waiting', 'no_book',"
		" now(), 1000000000 FROM library_root r, generate_series(1, 1000) g WHERE r.mode = 'import'");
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
		"Only a library folder for Books can be an import folder."));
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
	g_assert_nonnull(strstr(error->message, "that Axis keeps in its library, and Axis moves the books put into an "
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

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/books/import-folder/filed", Fixture, NULL, test_filed);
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
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/add-books-off", Fixture, NULL, test_add_books_off);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/read-only", Fixture, NULL, test_read_only);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/restart-in-each-state", Fixture, NULL, test_restart_in_each_state);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/restart-placed", Fixture, NULL, test_restart_placed);
	AXIS_TEST_ADD_DB_CASE("/books/import-folder/bounds", Fixture, NULL, test_bounds);
	AXIS_TEST_ADD_DB_CASE("/storage/import-folder/kind-refused", Fixture, NULL, test_kind_refused);
	return g_test_run();
}
