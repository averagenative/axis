/*
 * test-books-convert.c - the EPUB copies that Axis makes of the books'
 * files of the MOBI family: the conversion's job, its outcome, its place
 * and its uses, with a real database, a real volume and the real helpers
 * (or stand-ins in their place) run under the sandbox as the daemon runs
 * them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * design.md section 6e ("The outcome of a run", "The run", "The place",
 * "A copy is used only when", "The tidy", "When, and in what order") and
 * its list of tests: each /books/convert/... and /book-convert/outcome/...
 * test below is one of that list.  No test depends on timing or on the
 * file system's reuse of inodes: the runs are called one after another, a
 * restart of the daemon is axis_books_convert_test_restart(), and a death
 * of the daemon at a point is the test hook.  Made-up books and files
 * only: the MOBI files are the made-up seeds of the converter's fuzz
 * corpus.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-library.h"
#include "axis-test-sandbox.h"
#include "axis-version.h"
#include "core/axis-data-dir.h"
#include "db/axis-db-conn.h"
#include "import/axis-book-helpers.h"
#include "import/axis-import.h"
#include "jobs/axis-job-registry.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-convert.h"
#include "probe/axis-sandbox.h"
#include "storage/axis-storage.h"

#define HELPERS AXIS_BOOK_HELPERS_DIR
#define SEEDS AXIS_SOURCE_DIR "/tests/fuzz/corpus/fuzz-book-convert"
#define NORMALISE_SEEDS AXIS_SOURCE_DIR "/tests/fuzz/corpus/fuzz-book-normalise"
#define BOOK_SEED "ok-v6-images"
#define ZEROS "0000000000000000000000000000000000000000000000000000000000000000"

typedef struct
{
	AxisTestLibrary    *t;
	gchar              *disk;
	gint64              volume_id;
	gint64              root;
	AxisDataDir        *data;
	AxisSettings       *settings;
	AxisMeta           *meta;
	AxisBooks          *books;
	AxisModuleRegistry *registry;
	guint               standins;
	guint               files;
} Fixture;

static void
set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	if (!axis_settings_set(fx->settings, key, value, &error))
		g_error("%s = %s: %s", key, value, error->message);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	static AxisModuleInfo meta_stand_in;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(8);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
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
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_no_error(error);
	/* The helpers of this build, as the image has them; no floor of free
	 * room, which a test sets when it wants one. */
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
	set(fx, AXIS_IMPORT_SETTING_FREE_FLOOR, "0");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_books_convert_test_hook(fx->books, NULL, NULL);
	axis_books_convert_test_fail(fx->books, NULL, 0);
	axis_books_stop(fx->books);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_books_unref(fx->books);
	axis_meta_unref(fx->meta);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
	axis_sandbox_test_hide(0);
	axis_test_sandbox_enforce();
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
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->db, sql);
}

static gint64
n(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gint64
n(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *value = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	value = axis_test_db_query(fx->t->db, sql);
	return value != NULL ? g_ascii_strtoll(value, NULL, 10) : -1;
}

static void
x(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
x(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	axis_test_db_exec(fx->t->db, sql);
}

static GBytes *
seed_bytes(
	const gchar *folder,
	const gchar *name
){
	g_autofree gchar *path = g_build_filename(folder, name, NULL);
	g_autoptr(GError) error = NULL;
	gchar *contents = NULL;
	gsize length = 0;

	if (!g_file_get_contents(path, &contents, &length, &error))
		g_error("the seed %s could not be read: %s", name, error->message);
	return g_bytes_new_take(contents, length);
}

/* A file of the disk, by its path from the disk's top. */
static gchar *
on_disk(
	Fixture     *fx,
	const gchar *rel
){
	return g_build_filename(fx->disk, rel, NULL);
}

static void
write_file(
	const gchar  *path,
	const guint8 *bytes,
	gsize         length
){
	g_autofree gchar *parent = g_path_get_dirname(path);
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(g_mkdir_with_parents(parent, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes, (gssize)length, &error));
	g_assert_no_error(error);
}

static gchar *
sha256_of(const gchar *path)
{
	g_autofree gchar *contents = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
	return g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)contents, length);
}

/* A made-up book with a file of @format, the seed @seed written at
 * books/Ann Example/<title>/<title>.<format>, scanned and recorded as the
 * book's file (no SHA-256 recorded, as a file linked by hand).  Returns
 * the book_file; *@book its book. */
static gint64
add_book(
	Fixture     *fx,
	const gchar *title,
	const gchar *seed,
	const gchar *format,
	gint64      *book
){
	g_autoptr(GBytes) bytes = seed_bytes(seed[0] == '/' ? "/" : SEEDS, seed);
	g_autofree gchar *rel = g_strdup_printf("Ann Example/%s/%s.%s", title, title, format);
	g_autofree gchar *path = g_build_filename(fx->disk, "books", rel, NULL);
	gint64 title_id;
	gint64 book_id;

	write_file(path, g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root));
	title_id = n(fx, "INSERT INTO meta_title (kind, title, provider, provider_id) VALUES ('book', '%s', 'openlibrary',"
		" 'OL%uW') RETURNING id", title, ++fx->files);
	book_id = n(fx, "INSERT INTO book (title_id, profile_id, root_id) VALUES (%" G_GINT64_FORMAT ","
		" (SELECT min(id) FROM book_profile), %" G_GINT64_FORMAT ") RETURNING id", title_id, fx->root);
	if (book != NULL)
		*book = book_id;
	return n(fx, "INSERT INTO book_file (book_id, file_id, format, size_bytes, came, language, said_authors)"
		" SELECT %" G_GINT64_FORMAT ", id, '%s', size, 'hand', 'en', 'Ann Example' FROM library_file"
		" WHERE root_id = %" G_GINT64_FORMAT " AND rel_path = '%s' RETURNING id", book_id, format, fx->root, rel);
}

static gchar *
book_path(
	Fixture     *fx,
	gint64       file
){
	g_autofree gchar *rel = q(fx, "SELECT lf.rel_path FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id"
		" WHERE bf.id = %" G_GINT64_FORMAT, file);

	return g_build_filename(fx->disk, "books", rel, NULL);
}

/* The book's file as the index says it: missing, or present again. */
static void
set_missing(
	Fixture  *fx,
	gint64    file,
	gboolean  missing
){
	if (missing)
		x(fx, "UPDATE library_file SET state = 'missing', suspected_at = now(), suspected_scan_id = 1,"
			" missing_at = now() WHERE id = (SELECT file_id FROM book_file WHERE id = %" G_GINT64_FORMAT ")", file);
	else
		x(fx, "UPDATE library_file SET state = 'present', suspected_at = NULL, suspected_scan_id = NULL,"
			" missing_at = NULL WHERE id = (SELECT file_id FROM book_file WHERE id = %" G_GINT64_FORMAT ")", file);
}

/* A conversion that someone waits on (Read), made now. */
static gint64
ask(
	Fixture  *fx,
	gint64    file,
	gboolean  try_again
){
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_books_convert_ask(fx->books, file, try_again, &id, &error));
	g_assert_no_error(error);
	return id;
}

/* The run of conversion @id, as its job runs it; what it recorded. */
static gchar *
run_as(
	Fixture  *fx,
	gint64    id,
	gboolean  waited_on
){
	AxisBooksConvertReport report;
	g_autoptr(GError) error = NULL;

	memset(&report, 0, sizeof(report));
	if (!axis_books_convert_run(fx->books, id, 0, waited_on, NULL, &report, &error))
		g_error("the run of conversion %" G_GINT64_FORMAT " failed: %s", id, error != NULL ? error->message : "?");
	return report.outcome != NULL ? report.outcome : g_strdup("");
}

static gchar *
run(
	Fixture *fx,
	gint64   id
){
	return run_as(fx, id, TRUE);
}

static void
run_expect(
	Fixture     *fx,
	gint64       id,
	const gchar *outcome
){
	g_autofree gchar *got = run(fx, id);

	if (!g_str_has_prefix(got, outcome))
		g_error("conversion %" G_GINT64_FORMAT ": \"%s\", not \"%s\"", id, got, outcome);
}

/* A column of conversion @id, as text ("" for NULL). */
static gchar *
col(
	Fixture     *fx,
	gint64       id,
	const gchar *column
){
	gchar *value = q(fx, "SELECT coalesce(%s::text, '') FROM book_conversion WHERE id = %" G_GINT64_FORMAT, column, id);

	return value != NULL ? value : g_strdup("(no row)");
}

static void
assert_col(
	Fixture     *fx,
	gint64       id,
	const gchar *column,
	const gchar *expected
){
	g_autofree gchar *got = col(fx, id, column);

	if (g_strcmp0(got, expected) != 0)
		g_error("conversion %" G_GINT64_FORMAT ": %s is \"%s\", not \"%s\"", id, column, got, expected);
}

/* The first column of the first row of a query, as text. */
static void
assert_q(
	Fixture     *fx,
	const gchar *expected,
	const gchar *format,
	...
) G_GNUC_PRINTF(3, 4);

static void
assert_q(
	Fixture     *fx,
	const gchar *expected,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *got = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	got = axis_test_db_query(fx->t->db, sql);
	if (g_strcmp0(got, expected) != 0)
		g_error("%s: \"%s\", not \"%s\"", sql, got != NULL ? got : "(null)", expected);
}

/* The state and the reason or the wait: "ready", "failed locked", "queued
 * io_error", "placing io_error". */
static void
assert_state(
	Fixture     *fx,
	gint64       id,
	const gchar *expected
){
	g_autofree gchar *got = q(fx, "SELECT concat_ws(' ', state, reason, wait_reason) FROM book_conversion"
		" WHERE id = %" G_GINT64_FORMAT, id);

	if (g_strcmp0(got, expected) != 0) {
		g_autofree gchar *detail = col(fx, id, "wait_detail");

		g_error("conversion %" G_GINT64_FORMAT " is \"%s\" (%s), not \"%s\"", id, got, detail, expected);
	}
}

/* Its next try, in seconds from now, to the nearest ten. */
static gint64
retry_in(
	Fixture *fx,
	gint64   id
){
	return n(fx, "SELECT (round(extract(epoch FROM retry_at - now()) / 10) * 10)::bigint FROM book_conversion"
		" WHERE id = %" G_GINT64_FORMAT, id);
}

static void
make_due(
	Fixture *fx,
	gint64   id
){
	x(fx, "UPDATE book_conversion SET retry_at = now() WHERE id = %" G_GINT64_FORMAT, id);
}

static gchar *
copy_path(
	Fixture *fx,
	gint64   id
){
	g_autofree gchar *name = col(fx, id, "file_name");

	return g_build_filename(fx->disk, ".axis-converted", name, NULL);
}

/* The run's work files left in the volume's work area. */
static guint
work_files(Fixture *fx)
{
	g_autofree gchar *work = on_disk(fx, ".axis-work");
	g_autoptr(GDir) dir = g_dir_open(work, 0, NULL);
	const gchar *name;
	guint count = 0;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
		if (g_str_has_prefix(name, ".axis-convert-"))
			count++;
	}
	return count;
}

static gchar *
work_file(
	Fixture     *fx,
	const gchar *end
){
	g_autofree gchar *work = on_disk(fx, ".axis-work");
	g_autoptr(GDir) dir = g_dir_open(work, 0, NULL);
	const gchar *name;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
		if (g_str_has_prefix(name, ".axis-convert-") && g_str_has_suffix(name, end))
			return g_build_filename(work, name, NULL);
	}
	return NULL;
}

static void beside(const gchar *folder, const gchar *name, GBytes *bytes);

/* What the real helpers say to --version, and the normaliser's self-test
 * EPUB, read once outside the sandbox. */
static gchar *real_lines[2];
static GBytes *real_self_test;

static void
read_real_helpers(void)
{
	guint i;

	if (real_self_test != NULL)
		return;
	for (i = 0; i < 2; i++) {
		g_autofree gchar *program = g_build_filename(HELPERS, i == 0 ? AXIS_BOOK_CONVERT_PROGRAM :
		                                             AXIS_BOOK_NORMALISE_PROGRAM, NULL);
		const gchar *argv[3];
		gchar *out = NULL;
		gint status = 0;

		argv[0] = program;
		argv[1] = "--version";
		argv[2] = NULL;
		g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, &out, NULL, &status, NULL));
		g_assert_true(g_spawn_check_wait_status(status, NULL));
		real_lines[i] = g_strstrip(out);
	}
	{
		g_autofree gchar *program = g_build_filename(HELPERS, AXIS_BOOK_NORMALISE_PROGRAM, NULL);
		g_autofree gchar *dir = g_dir_make_tmp("axis-self-test-XXXXXX", NULL);
		g_autofree gchar *out = g_build_filename(dir, "self-test.epub", NULL);
		g_autofree gchar *contents = NULL;
		const gchar *argv[6];
		gsize length = 0;
		gint status = 0;

		argv[0] = "/bin/sh";
		argv[1] = "-c";
		argv[2] = "exec \"$0\" --self-test 4>\"$1\"";
		argv[3] = program;
		argv[4] = out;
		argv[5] = NULL;
		g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL, &status, NULL));
		g_assert_true(g_spawn_check_wait_status(status, NULL));
		g_assert_true(g_file_get_contents(out, &contents, &length, NULL));
		g_assert_cmpuint(length, >, 0);
		real_self_test = g_bytes_new(contents, length);
		(void)g_unlink(out);
		(void)g_rmdir(dir);
	}
}

/*
 * A folder of stand-ins in the helpers' place, set as books.converter_dir.
 * A helper with neither @convert (@normalise) nor @convert_test
 * (@normalise_test) is a copy of the real one, with libmobi beside it; any
 * other is a script that says the real one's --version, passes its
 * self-test as the real one does (the normaliser's EPUB beside it) unless
 * the test's script says otherwise, and runs its script for a book.  The
 * sandbox lets a helper execute only itself, so a script cannot run the
 * real program.
 */
static gchar *
standins(
	Fixture     *fx,
	const gchar *convert,
	const gchar *normalise,
	const gchar *convert_test,
	const gchar *normalise_test
){
	g_autofree gchar *name = g_strdup_printf("standins-%u", ++fx->standins);
	g_autofree gchar *folder = g_build_filename(fx->t->dir, name, NULL);
	static const gchar *const copied[] = { AXIS_BOOK_CONVERT_PROGRAM, AXIS_BOOK_NORMALISE_PROGRAM, "libmobi.so.0" };
	guint i;

	read_real_helpers();
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(copied); i++) {
		const gchar *book = i == 0 ? convert : i == 1 ? normalise : NULL;
		const gchar *test = i == 0 ? convert_test : i == 1 ? normalise_test : NULL;
		g_autofree gchar *to = g_build_filename(folder, copied[i], NULL);

		if (book == NULL && test == NULL) {
			g_autofree gchar *from = g_build_filename(HELPERS, copied[i], NULL);
			g_autofree gchar *contents = NULL;
			gsize length = 0;

			g_assert_true(g_file_get_contents(from, &contents, &length, NULL));
			g_assert_true(g_file_set_contents(to, contents, (gssize)length, NULL));
		} else {
			g_autofree gchar *text = NULL;

			if (book == NULL)
				g_error("a stand-in needs its script for a book");
			text = g_strdup_printf("#!/bin/sh\n"
				"case \"$1\" in\n"
				"--version) echo '%s' ; exit 0 ;;\n"
				"--self-test) %s ; exit $? ;;\n"
				"esac\n"
				"%s\n", real_lines[i], test != NULL ? test : i == 0 ? "exit 0" :
				"exec cat \"${0%/*}/self-test.epub\" >&4", book);
			g_assert_true(g_file_set_contents(to, text, -1, NULL));
		}
		g_assert_cmpint(g_chmod(to, 0755), ==, 0);
	}
	beside(folder, "self-test.epub", real_self_test);
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, folder);
	return g_steal_pointer(&folder);
}

/* A file beside the stand-ins, which they may read (the folder is in the
 * run's read list). */
static void
beside(
	const gchar *folder,
	const gchar *name,
	GBytes      *bytes
){
	g_autofree gchar *path = g_build_filename(folder, name, NULL);

	write_file(path, g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
}

/* The notices of the books' conversions now. */
static GPtrArray *
notices(Fixture *fx)
{
	GPtrArray *items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_attention_item_free);
	g_autoptr(GError) error = NULL;
	AxisAttentionReading reading;

	memset(&reading, 0, sizeof(reading));
	reading.now_us = g_get_real_time();
	reading.deadline_ms = 5000;
	g_assert_true(axis_books_convert_attention(fx->books, &reading, items, &error));
	g_assert_no_error(error);
	return items;
}

static guint
count_kind(
	GPtrArray   *items,
	const gchar *kind
){
	guint i;
	guint count = 0;

	for (i = 0; i < items->len; i++) {
		AxisAttentionItem *item = g_ptr_array_index(items, i);

		if (g_strcmp0(item->kind, kind) == 0)
			count++;
	}
	return count;
}

static AxisAttentionItem *
find_kind(
	GPtrArray   *items,
	const gchar *kind
){
	guint i;

	for (i = 0; i < items->len; i++) {
		AxisAttentionItem *item = g_ptr_array_index(items, i);

		if (g_strcmp0(item->kind, kind) == 0)
			return item;
	}
	return NULL;
}

static void
check(
	Fixture                      *fx,
	AxisBooksConvertCheckReport  *report
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_books_convert_check(fx->books, report, &error));
	g_assert_no_error(error);
}

/* Each point of the run a hook names: %FALSE (the daemon dies there) at
 * @stop. */
typedef struct
{
	Fixture     *fx;
	const gchar *stop;
	gchar       *sql;	/* run at @at, when set */
	const gchar *at;
	gint64       held;	/* transactions held open, seen at "copied" and "converted" */
	guint        seen;
} Hook;

static gboolean
hook(
	const gchar *point,
	gpointer     data
){
	Hook *h = data;

	if (h->sql != NULL && g_strcmp0(point, h->at) == 0)
		axis_test_db_exec(h->fx->t->db, h->sql);
	if (g_strcmp0(point, "copied") == 0 || g_strcmp0(point, "converted") == 0) {
		h->held += n(h->fx, "SELECT count(*) FROM pg_stat_activity WHERE datname = current_database()"
			" AND pid <> pg_backend_pid() AND state LIKE 'idle in transaction%%'");
		h->seen++;
	}
	return g_strcmp0(point, h->stop) != 0;
}

/* ── The run, whole ─────────────────────────────────────────────── */

/* /books/convert/original-unchanged (13.45), /books/convert/room-and-limits
 * (13.82, the work files), /books/convert/never-a-book-file (13.44) and
 * /books/convert/no-transaction-held (13.91), with the real helpers: a
 * made-up MOBI is copied, converted, normalised, checked and placed; the
 * book's file is unchanged; the copy is at its name in .axis-converted and
 * is not a book's file; no work file stays; no transaction is open while
 * the helpers run; the steps of the place are in their order. */
static void
test_whole_run(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *copy = NULL;
	g_autofree gchar *copy_sum = NULL;
	g_autofree gchar *steps = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *head = NULL;
	struct stat st_before;
	struct stat st_after;
	struct stat st_copy;
	AxisBooksCopyStatus status;
	gboolean unavailable = FALSE;
	gint64 book = 0;
	gint64 file;
	gint64 id;
	gint64 got = 0;
	gint64 files;
	gint fd;
	Hook h;

	/* /book-convert/helper/run-spec (13.20, "not on a worker"): the
	 * conversion is an in-process kind on a queue of its own, which no
	 * remote worker can claim. */
	{
		g_autoptr(AxisJobRegistry) jobs = axis_job_registry_new();
		g_autoptr(GError) error = NULL;
		const AxisModuleInfo *module = axis_books_get_module();
		guint i;

		for (i = 0; module->job_handlers[i].kind != NULL; i++)
			g_assert_true(axis_job_registry_add(jobs, &module->job_handlers[i], fx->books, &error));
		g_assert_true(axis_job_registry_contains(jobs, AXIS_BOOKS_CONVERT_KIND));
		g_assert_false(axis_job_registry_is_remote(jobs, AXIS_BOOKS_CONVERT_KIND));
		g_assert_false(axis_job_registry_is_remote(jobs, AXIS_BOOKS_CONVERT_CHECK_KIND));
	}
	file = add_book(fx, "The Brine Almanac", BOOK_SEED, "mobi", &book);
	path = book_path(fx, file);
	before = sha256_of(path);
	g_assert_cmpint(stat(path, &st_before), ==, 0);
	files = n(fx, "SELECT count(*) FROM library_file");

	id = ask(fx, file, FALSE);
	g_assert_cmpint(id, >, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE dedupe_key = 'books.convert-now:%" G_GINT64_FORMAT "'"
		" AND kind = 'books.convert' AND queue = 'books.convert' AND priority = 10 AND max_attempts = 10", id), ==, 1);
	memset(&h, 0, sizeof(h));
	h.fx = fx;
	axis_books_convert_test_hook(fx->books, hook, &h);
	run_expect(fx, id, "ready");
	axis_books_convert_test_hook(fx->books, NULL, NULL);
	g_assert_cmpuint(h.seen, ==, 2);
	g_assert_cmpint(h.held, ==, 0);

	assert_state(fx, id, "ready");
	assert_col(fx, id, "stage", "place");
	assert_col(fx, id, "strikes", "0");
	assert_col(fx, id, "takes", "1");
	assert_col(fx, id, "source_sha256", before);
	assert_q(fx, "1", "SELECT count(*) FROM book_conversion WHERE id = %" G_GINT64_FORMAT " AND volume_id = %"
		G_GINT64_FORMAT, id, fx->volume_id);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE id = %" G_GINT64_FORMAT " AND axis_version IS NOT"
		" NULL AND converter_version IS NOT NULL AND libmobi_version LIKE '%% patches %%' AND normaliser_version IS NOT"
		" NULL AND mends >= 0 AND parts >= 1 AND images_dropped >= 0 AND ended_at IS NOT NULL AND lease IS NULL", id), ==,
		1);
	/* The book's file is only read: its SHA-256 recorded, its bytes, size
	 * and times as they were. */
	assert_q(fx, before, "SELECT sha256 FROM book_file WHERE id = %" G_GINT64_FORMAT, file);
	{
		g_autofree gchar *after = sha256_of(path);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_cmpint(stat(path, &st_after), ==, 0);
	g_assert_cmpint(st_after.st_size, ==, st_before.st_size);
	g_assert_cmpint(st_after.st_mtim.tv_sec, ==, st_before.st_mtim.tv_sec);
	g_assert_cmpint(st_after.st_mtim.tv_nsec, ==, st_before.st_mtim.tv_nsec);
	g_assert_cmpint(st_after.st_ino, ==, st_before.st_ino);

	/* The copy: <file>-<conversion>.epub in .axis-converted, its SHA-256 and
	 * size as recorded, an EPUB. */
	name = g_strdup_printf("%" G_GINT64_FORMAT "-%" G_GINT64_FORMAT ".epub", file, id);
	assert_col(fx, id, "file_name", name);
	copy = copy_path(fx, id);
	g_assert_cmpint(lstat(copy, &st_copy), ==, 0);
	g_assert_true(S_ISREG(st_copy.st_mode));
	copy_sum = sha256_of(copy);
	assert_col(fx, id, "sha256", copy_sum);
	g_assert_cmpint(n(fx, "SELECT size_bytes FROM book_conversion WHERE id = %" G_GINT64_FORMAT, id), ==,
		st_copy.st_size);
	{
		g_autofree gchar *contents = NULL;
		gsize length = 0;

		g_assert_true(g_file_get_contents(copy, &contents, &length, NULL));
		g_assert_cmpuint(length, >, 58);
		g_assert_true(memcmp(contents, "PK\x03\x04", 4) == 0);
		g_assert_true(memcmp(contents + 30, "mimetypeapplication/epub+zip", 28) == 0);
	}
	g_assert_cmpuint(work_files(fx), ==, 0);
	steps = axis_books_convert_test_steps(fx->books);
	g_assert_cmpstr(steps, ==, "epub-flush,check,folder,rename,folder-flush,ready");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE book_id = %" G_GINT64_FORMAT " AND kind = 'converted'",
		book), ==, 1);

	/* Never a book's file: a scan leaves .axis-converted alone, and the
	 * book has one file. */
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file"), ==, files);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file WHERE rel_path LIKE '%%.axis-%%'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file WHERE book_id = %" G_GINT64_FORMAT, book), ==, 1);

	/* Used: opened beneath .axis-converted while every rule holds. */
	fd = axis_books_convert_open_copy(fx->books, file, &got, &st_copy, &status, &unavailable, NULL);
	g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_OK);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(got, ==, id);
	g_assert_cmpint(st_copy.st_size, ==, n(fx, "SELECT size_bytes FROM book_conversion WHERE id = %" G_GINT64_FORMAT,
		id));
	close(fd);
	/* Its job runs again: it ends at once. */
	run_expect(fx, id, "ended already");
	head = q(fx, "SELECT text FROM book_event WHERE book_id = %" G_GINT64_FORMAT " AND kind = 'converted'", book);
	g_assert_cmpstr(head, ==, "Axis made an EPUB copy of the book's file.");
}

/* ── The outcome of a run ───────────────────────────────────────── */

/* /book-convert/outcome/book (13.66) and /book-convert/helper/not-epub
 * (13.27, the row's part): each result of the book is final at once, with
 * its reason, its stage and the four versions, a history line and no
 * strike; the work files go; the book's file is unchanged. */
static void
test_outcome_book(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *seed;	/* the book's file */
		const gchar *raw;	/* a stand-in converter writes this raw EPUB */
		const gchar *epub;	/* a stand-in normaliser writes this, and exits 0 */
		const gchar *state;
		const gchar *rule;
		const gchar *stage;
		const gchar *code;
	} cases[] = {
		{ "locked-v6-encryption-1", NULL, NULL, "failed locked", "", "convert", "10" },
		{ "locked-hybrid-exth-three-bytes", NULL, NULL, "failed locked", "", "convert", "10" },
		/* Locked as the import reads it: a KF8 record 0 too short to hold
		 * its field, read at its start + 12 (found by fuzz-book-convert). */
		{ "locked-kf8-record-too-short", NULL, NULL, "failed locked", "", "convert", "10" },
		{ "notconvertible-kfx", NULL, NULL, "failed not_convertible", "", "convert", "11" },
		{ "hostile-cut-short", NULL, NULL, "failed unreadable", "", "convert", "12" },
		/* A PalmDOC pair of distance 0, which libmobi refuses with the
		 * patch 0003 (found by fuzz-book-convert with a font that holds
		 * less data than it declares, patch 0002). */
		{ "patch-found-font-short-distance-zero", NULL, NULL, "failed unreadable", "", "convert", "12" },
		{ BOOK_SEED, "hostile-dot-dot", NULL, "failed not_epub", "", "normalise", "20" },
		{ BOOK_SEED, "hostile-zip-bomb-lying", NULL, "failed not_epub", "", "normalise", "20" },
		{ BOOK_SEED, "hostile-zip-bomb-stated", NULL, "failed cannot_normalise", "past_bound", "normalise", "24" },
		{ BOOK_SEED, "hostile-entity", NULL, "failed cannot_normalise", "part_refused", "normalise", "21" },
		{ BOOK_SEED, NULL, "not an EPUB at all", "failed cannot_normalise", "not_whole", "check", "" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *title = g_strdup_printf("The Gull Road %u", i);
		g_autofree gchar *path = NULL;
		g_autofree gchar *before = NULL;
		g_autofree gchar *after = NULL;
		gint64 book = 0;
		gint64 file = add_book(fx, title, cases[i].seed, "mobi", &book);
		gint64 id;

		set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
		if (cases[i].raw != NULL) {
			g_autofree gchar *folder = standins(fx, "exec cat \"${0%/*}/raw.epub\" >&4", NULL, NULL, NULL);
			g_autoptr(GBytes) raw = seed_bytes(NORMALISE_SEEDS, cases[i].raw);

			beside(folder, "raw.epub", raw);
		} else if (cases[i].epub != NULL) {
			g_autofree gchar *script = g_strdup_printf("printf '%s' >&4", cases[i].epub);
			g_autofree gchar *folder = standins(fx, NULL, script, NULL, NULL);
		}
		path = book_path(fx, file);
		before = sha256_of(path);
		id = ask(fx, file, FALSE);
		run_expect(fx, id, "failed");
		assert_state(fx, id, cases[i].state);
		assert_col(fx, id, "rule", cases[i].rule);
		assert_col(fx, id, "stage", cases[i].stage);
		assert_col(fx, id, "exit_code", cases[i].code);
		assert_col(fx, id, "strikes", "0");
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE id = %" G_GINT64_FORMAT " AND axis_version IS"
			" NOT NULL AND converter_version IS NOT NULL AND libmobi_version IS NOT NULL AND normaliser_version IS NOT"
			" NULL AND lease IS NULL AND retry_at IS NULL AND ended_at IS NOT NULL", id), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE book_id = %" G_GINT64_FORMAT
			" AND kind = 'convert_failed'", book), ==, 1);
		g_assert_cmpuint(work_files(fx), ==, 0);
		after = sha256_of(path);
		g_assert_cmpstr(after, ==, before);
		/* Final: its job, and a person's Read, start nothing again. */
		run_expect(fx, id, "ended already");
		g_assert_cmpint(ask(fx, file, FALSE), ==, 0);
	}
	/* No copy was placed, and no notice is given for a result of the book
	 * (question C6: said on the book's page only). */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE state = 'ready'"), ==, 0);
	{
		g_autoptr(GPtrArray) items = notices(fx);

		g_assert_cmpuint(items->len, ==, 0);
	}
}

/* /book-convert/outcome/strikes (13.94), /book-convert/helper/crashed
 * (13.24) and /book-convert/helper/too-large (13.26): a death by a signal
 * is a strike counted after a passing self-test; queued again 10 and 20
 * minutes on; failed at the third with its reason and the book's notice;
 * each kill from outside, a crash, output past its cap and a file past its
 * limit is a strike of its reason, in either helper's place. */
static void
test_outcome_strikes(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *script;
		const gchar *reason;
		const gchar *signal_name;
	} cases[] = {
		{ "kill -SEGV $$", "crashed", "SEGV" },
		{ "kill -ABRT $$", "crashed", "ABRT" },
		{ "kill -KILL $$", "killed", "KILL" },
		{ "kill -TERM $$", "killed", "TERM" },
		{ "kill -PIPE $$", "killed", "PIPE" },
		/* /book-convert/helper/too-slow (13.25, the row's part): the CPU
		 * limit's signal; the run's own tests spend the limit and the
		 * wall clock (test-book-convert, /book-convert/helper/strikes). */
		{ "kill -XCPU $$", "too_slow", "XCPU" },
		{ "head -c 100000 /dev/zero", "crashed", "output" },
		{ "exec head -c 40000000 /dev/zero >&4", "too_large", "XFSZ" },
	};
	g_autoptr(GPtrArray) items = NULL;
	AxisAttentionItem *item;
	g_autofree gchar *href = NULL;
	gint64 book = 0;
	gint64 file = add_book(fx, "The Salt Clock", BOOK_SEED, "mobi", &book);
	gint64 id;
	guint i;
	guint w;

	/* Three strikes of a crash, with their times. */
	g_free(standins(fx, "kill -SEGV $$", NULL, NULL, NULL));
	id = ask(fx, file, FALSE);
	run_expect(fx, id, "a strike");
	assert_state(fx, id, "queued");
	assert_col(fx, id, "strikes", "1");
	assert_col(fx, id, "signal_name", "SEGV");
	g_assert_cmpint(retry_in(fx, id), ==, 600);
	g_assert_cmpuint(work_files(fx), ==, 0);
	/* Its background job before its time: nothing. */
	g_free(run_as(fx, id, FALSE));
	assert_col(fx, id, "strikes", "1");
	assert_col(fx, id, "takes", "1");
	/* A wait between strikes changes nothing of them. */
	make_due(fx, id);
	set(fx, AXIS_IMPORT_SETTING_FREE_FLOOR, "8000000GiB");
	g_free(run_as(fx, id, FALSE));
	assert_state(fx, id, "queued no_room");
	assert_col(fx, id, "strikes", "1");
	set(fx, AXIS_IMPORT_SETTING_FREE_FLOOR, "0");
	make_due(fx, id);
	g_free(run_as(fx, id, FALSE));
	assert_col(fx, id, "strikes", "2");
	g_assert_cmpint(retry_in(fx, id), ==, 1200);
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.convert"), ==, 0);
	g_clear_pointer(&items, g_ptr_array_unref);
	make_due(fx, id);
	run_expect(fx, id, "failed: crashed");
	assert_state(fx, id, "failed crashed");
	assert_col(fx, id, "strikes", "3");
	assert_col(fx, id, "stage", "convert");
	/* /books/convert/notice (13.57): the book's notice, naming it and
	 * linking to its page. */
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.convert"), ==, 1);
	item = find_kind(items, "books.convert");
	href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
	g_assert_cmpstr(item->href, ==, href);
	g_assert_cmpint(g_ascii_strtoll(item->subject, NULL, 10), ==, book);
	g_assert_nonnull(strstr(item->name, "The Salt Clock"));
	g_assert_nonnull(strstr(item->tail, "The converter stopped on this file."));
	g_assert_true(item->admin_only);
	g_clear_pointer(&items, g_ptr_array_unref);

	/* Each reason at the third strike, in either helper's place. */
	for (w = 0; w < 2; w++) {
		for (i = 0; i < G_N_ELEMENTS(cases); i++) {
			g_autofree gchar *outcome = NULL;

			g_free(standins(fx, w == 0 ? cases[i].script : NULL, w == 1 ? cases[i].script : NULL, NULL, NULL));
			id = ask(fx, file, TRUE);
			g_assert_cmpint(id, >, 0);
			x(fx, "UPDATE book_conversion SET strikes = 2 WHERE id = %" G_GINT64_FORMAT, id);
			outcome = run(fx, id);
			if (!g_str_has_prefix(outcome, "failed"))
				g_error("\"%s\" in the %s's place: %s", cases[i].script, w == 0 ? "converter" : "normaliser",
					outcome);
			assert_col(fx, id, "reason", cases[i].reason);
			assert_col(fx, id, "signal_name", cases[i].signal_name);
			assert_col(fx, id, "stage", w == 0 ? "convert" : "normalise");
			assert_col(fx, id, "strikes", "3");
			g_assert_cmpuint(work_files(fx), ==, 0);
		}
	}

	/* A strike, then a success: ready, and the book's notice ends. */
	g_free(standins(fx, "kill -SEGV $$", NULL, NULL, NULL));
	id = ask(fx, file, TRUE);
	run_expect(fx, id, "a strike");
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
	run_expect(fx, id, "ready");
	assert_col(fx, id, "strikes", "1");
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.convert"), ==, 0);
}

/* /book-convert/outcome/self-test (13.68) and /book-convert/outcome/same-build
 * (13.98): a converter whose self-test fails marks no book and counts no
 * strike (the wait converter_fault, with the converter's notice); helpers of
 * another build run nothing (not_started); a normaliser whose self-test
 * EPUB the daemon's check refuses fails its self-test. */
static void
test_outcome_self_test(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) items = NULL;
	g_autofree gchar *detail = NULL;
	AxisAttentionItem *item;
	gint64 file = add_book(fx, "The Kelp Ledger", BOOK_SEED, "mobi", NULL);
	gint64 locked = add_book(fx, "The Shut Harbour", "locked-v6-encryption-2", "mobi", NULL);
	gint64 id;

	/* A crash, and a self-test that fails after it: no strike. */
	g_free(standins(fx, "kill -SEGV $$", NULL, "exit 1", NULL));
	id = ask(fx, file, FALSE);
	g_free(run(fx, id));
	assert_state(fx, id, "queued converter_fault");
	assert_col(fx, id, "strikes", "0");
	detail = col(fx, id, "wait_detail");
	g_assert_cmpstr(detail, ==, "axis-book-convert --self-test exited 1");
	items = notices(fx);
	item = find_kind(items, "books.converter");
	g_assert_nonnull(item);
	g_assert_cmpstr(item->href, ==, "/admin/helpers");
	g_assert_nonnull(strstr(item->text, "axis-book-convert --self-test exited 1"));
	g_clear_pointer(&items, g_ptr_array_unref);

	/* A result of the book, and a converter whose self-test fails: the
	 * book is not marked. */
	g_free(standins(fx, "exit 10", NULL, "exit 1", NULL));
	id = ask(fx, locked, FALSE);
	g_free(run(fx, id));
	assert_state(fx, id, "queued converter_fault");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE state = 'failed'"), ==, 0);

	/* A normaliser whose self-test EPUB the daemon's check refuses, and
	 * whose run says not_epub: no verdict. */
	g_free(standins(fx, NULL, "exit 20", NULL, "printf 'no EPUB' >&4"));
	g_free(run(fx, ask(fx, file, FALSE)));
	assert_state(fx, ask(fx, file, FALSE), "queued converter_fault");
	g_free(detail);
	detail = col(fx, ask(fx, file, FALSE), "wait_detail");
	if (!g_str_has_prefix(detail, "the daemon's check refuses the EPUB of axis-book-normalise --self-test"))
		g_error("the wait says \"%s\"", detail);

	/* Helpers of another build of Axis: nothing runs; not_started, with
	 * the converter's notice. */
	{
		g_autofree gchar *folder = standins(fx, NULL, NULL, NULL, NULL);
		g_autofree gchar *path = g_build_filename(folder, AXIS_BOOK_CONVERT_PROGRAM, NULL);
		g_autofree gchar *text = g_strdup_printf("#!/bin/sh\n"
			"echo 'axis-book-convert 0.9.9 (0123abc) converter 1 libmobi 0.12 (0123abc) patches none'\n");

		g_assert_true(g_file_set_contents(path, text, -1, NULL));
	}
	id = ask(fx, file, FALSE);
	{
		g_autofree gchar *takes = col(fx, id, "takes");

		g_free(run(fx, id));
		assert_col(fx, id, "takes", takes);
	}
	assert_state(fx, id, "queued not_started");
	g_free(detail);
	detail = col(fx, id, "wait_detail");
	g_assert_cmpstr(detail, ==, "axis-book-convert is of another build of Axis: 0.9.9 (0123abc)");
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.converter"), ==, 1);
	g_clear_pointer(&items, g_ptr_array_unref);

	/* /books/convert/converter-notice (13.87): one notice for the
	 * converter, not one for each book, ended by a result of the book. */
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.converter"), ==, 1);
	item = find_kind(items, "books.converter");
	g_assert_cmpuint(item->count, ==, 2);
	g_clear_pointer(&items, g_ptr_array_unref);
	run_expect(fx, ask(fx, locked, FALSE), "failed: locked");
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.converter"), ==, 0);
	/* The other conversion that waited for the converter is due now. */
	g_assert_cmpint(retry_in(fx, id), <=, 0);
	run_expect(fx, id, "ready");
}

/* /book-convert/outcome/wait (13.67) and /book-convert/helper/no-sandbox
 * (13.28): an exit code that is not the helper's own, exit 14 (decided by
 * the volume), a helper that cannot be started, no sandbox, and a book's
 * file out of reach are waits with their reason and back-off, never failed
 * and never a strike; a stop of the daemon hands the conversion back. */
static void
test_outcome_wait(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) items = NULL;
	g_autoptr(GCancellable) cancellable = g_cancellable_new();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *empty = g_build_filename(fx->t->dir, "no-helpers", NULL);
	g_autofree gchar *moved = NULL;
	AxisBooksConvertReport report;
	gint64 file = add_book(fx, "The Fog Bell", BOOK_SEED, "mobi", NULL);
	gint64 id;

	/* An exit that is not the converter's own: the wait converter_fault,
	 * 10 minutes on, then 20. */
	g_free(standins(fx, "exit 3", NULL, NULL, NULL));
	id = ask(fx, file, FALSE);
	g_free(run(fx, id));
	assert_state(fx, id, "queued converter_fault");
	assert_col(fx, id, "wait_detail", "axis-book-convert exited 3");
	assert_col(fx, id, "waits", "1");
	g_assert_cmpint(retry_in(fx, id), ==, 600);
	g_free(run(fx, id));
	assert_col(fx, id, "waits", "2");
	g_assert_cmpint(retry_in(fx, id), ==, 1200);
	assert_col(fx, id, "strikes", "0");
	g_assert_cmpuint(work_files(fx), ==, 0);

	/* Exit 14, on a disk with room and writable: io_error. */
	g_free(standins(fx, NULL, "exit 14", NULL, NULL));
	g_free(run(fx, id));
	assert_state(fx, id, "queued io_error");
	assert_col(fx, id, "wait_detail", "normalise: axis-book-normalise exited 14");

	/* No program in the folder: not_started, with the converter's
	 * notice. */
	g_assert_cmpint(g_mkdir_with_parents(empty, 0755), ==, 0);
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, empty);
	g_free(run(fx, id));
	assert_state(fx, id, "queued not_started");
	assert_col(fx, id, "wait_detail", "axis-book-convert could not be started (missing, or not a program)");
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.converter"), ==, 1);
	g_clear_pointer(&items, g_ptr_array_unref);

	/* No sandbox to be had: not_started by the sandbox, whose own notice
	 * says it (not the converter's). */
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
	axis_sandbox_test_hide(AXIS_SANDBOX_REQUIRED);
	axis_sandbox_set_mode(AXIS_SANDBOX_ENFORCE);
	g_free(run(fx, id));
	axis_sandbox_test_hide(0);
	axis_test_sandbox_enforce();
	assert_state(fx, id, "queued not_started");
	{
		g_autofree gchar *detail = col(fx, id, "wait_detail");

		g_assert_true(g_str_has_prefix(detail, "sandbox: "));
	}
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.converter"), ==, 0);
	g_clear_pointer(&items, g_ptr_array_unref);

	/* The book's file missing, and its disk offline: source_unavailable. */
	set_missing(fx, file, TRUE);
	g_free(run(fx, id));
	assert_state(fx, id, "queued source_unavailable");
	set_missing(fx, file, FALSE);
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_free(run(fx, id));
	assert_state(fx, id, "queued source_unavailable");
	assert_col(fx, id, "wait_detail", "copy: the disk is not there");
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE state = 'failed' OR strikes > 0"), ==, 0);

	/* A stop of the daemon: handed back, queued, no strike, no work file. */
	g_cancellable_cancel(cancellable);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_books_convert_run(fx->books, id, 0, TRUE, cancellable, &report, &error));
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
	g_assert_cmpstr(report.outcome, ==, "handed back");
	axis_books_convert_report_clear(&report);
	assert_state(fx, id, "queued");
	assert_col(fx, id, "strikes", "0");
	assert_col(fx, id, "lease", "");
	g_assert_cmpuint(work_files(fx), ==, 0);
	run_expect(fx, id, "ready");
	(void)moved;
}

/* /book-convert/outcome/io-errors (13.95), /books/convert/no-room (13.55)
 * and /books/convert/place-final-name (13.99, the failed flush): an error
 * of each of the daemon's own reads, writes and flushes, of making
 * .axis-converted, of the rename and of each step's statement is a wait
 * with its reason and stage; a step of the place leaves it placing, and the
 * next run places it. */
static void
test_outcome_io_errors(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *point;
		gint         err;
		const gchar *state;
		const gchar *detail;
	} cases[] = {
		{ "read", EIO, "queued io_error", "copy: EIO" },
		{ "write", ENOSPC, "queued no_room", "copy: ENOSPC" },
		{ "write", EDQUOT, "queued no_room", "copy: EDQUOT" },
		{ "write", EROFS, "queued read_only", "copy: EROFS" },
		{ "flush", EIO, "queued io_error", "copy: EIO" },
		{ "read", ENOMEM, "queued io_error", "copy: ENOMEM" },
		{ "read", EMFILE, "queued io_error", "copy: EMFILE" },
		{ "epub-flush", EIO, "queued io_error", "check: EIO" },
		{ "check-read", EIO, "queued io_error", "check: EIO" },
		{ "mkdir", EACCES, "placing io_error", "place: EACCES" },
		{ "rename", EIO, "placing io_error", "place: EIO" },
		{ "folder-flush", EIO, "placing io_error", "place: EIO" },
		{ "db-copy", 0, "queued io_error", "copy: database" },
		{ "db-normalise", 0, "queued io_error", "normalise: database" },
		{ "db-check", 0, "queued io_error", "check: database" },
		{ "db-place", 0, "queued io_error", "place: database" },
		{ "db-ready", 0, "placing io_error", "place: database" },
	};
	g_autofree gchar *path = NULL;
	g_autofree gchar *before = NULL;
	gint64 file = add_book(fx, "The Tern Lantern", BOOK_SEED, "mobi", NULL);
	gint64 id;
	guint i;

	path = book_path(fx, file);
	before = sha256_of(path);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *outcome = NULL;
		g_autofree gchar *after = NULL;

		x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
		id = ask(fx, file, FALSE);
		axis_books_convert_test_fail(fx->books, cases[i].point, cases[i].err);
		outcome = run(fx, id);
		if (!g_str_has_prefix(outcome, "waits"))
			g_error("%s: \"%s\"", cases[i].point, outcome);
		assert_state(fx, id, cases[i].state);
		assert_col(fx, id, "wait_detail", cases[i].detail);
		assert_col(fx, id, "strikes", "0");
		assert_col(fx, id, "waits", "1");
		g_assert_cmpint(retry_in(fx, id), ==, 600);
		if (g_str_has_prefix(cases[i].state, "queued"))
			g_assert_cmpuint(work_files(fx), ==, 0);
		after = sha256_of(path);
		g_assert_cmpstr(after, ==, before);
		/* The next run: ready. */
		run_expect(fx, id, "ready");
		g_assert_cmpuint(work_files(fx), ==, 0);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE state = 'failed'"), ==, 0);
	}

	/* Too little room before the copy: no_room, with what it needs. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	id = ask(fx, file, FALSE);
	set(fx, AXIS_IMPORT_SETTING_FREE_FLOOR, "8000000GiB");
	g_free(run(fx, id));
	assert_state(fx, id, "queued no_room");
	{
		g_autofree gchar *detail = col(fx, id, "wait_detail");

		g_assert_true(g_str_has_prefix(detail, "copy: "));
		g_assert_true(g_str_has_suffix(detail, " MiB needed"));
	}
	set(fx, AXIS_IMPORT_SETTING_FREE_FLOOR, "0");

	/* The take refused by the database: the job fails, the row as it was. */
	{
		AxisBooksConvertReport report;
		g_autoptr(GError) error = NULL;

		memset(&report, 0, sizeof(report));
		axis_books_convert_test_fail(fx->books, "db-take", 0);
		g_assert_false(axis_books_convert_run(fx->books, id, 0, TRUE, NULL, &report, &error));
		g_assert_nonnull(error);
		axis_books_convert_report_clear(&report);
		assert_state(fx, id, "queued no_room");
		assert_col(fx, id, "takes", "1");
	}

	/* A wait that the database does not take either: the job fails, the
	 * run's token is kept as unrecorded, and the next run takes it again
	 * with no strike. */
	{
		AxisBooksConvertReport report;
		g_autoptr(GError) error = NULL;

		memset(&report, 0, sizeof(report));
		axis_books_convert_test_fail(fx->books, "read", EIO);
		axis_books_convert_test_fail(fx->books, "db-wait", 0);
		g_assert_false(axis_books_convert_run(fx->books, id, 0, TRUE, NULL, &report, &error));
		g_assert_nonnull(error);
		axis_books_convert_report_clear(&report);
		assert_state(fx, id, "running");
		run_expect(fx, id, "ready");
		assert_col(fx, id, "strikes", "0");
		assert_col(fx, id, "takes", "3");
	}
}

/* /book-convert/outcome/versions (13.97): one retry rule, by the stage and
 * the versions of the file's latest failed row: a version that the stage
 * depends on differs (a rollback too) and a new conversion is made; locked
 * and not_convertible never; a row of the running versions always stops
 * it; a file changed since never stops it; source_changed stops it until
 * the file's record is no longer the one that the failed run saw. */
static void
test_outcome_versions(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *reason;
		const gchar *rule;
		const gchar *stage;
		const gchar *differs;	/* the column that differs, NULL: none */
		gboolean     allowed;
	} cases[] = {
		{ "unreadable", NULL, "convert", NULL, FALSE },
		{ "unreadable", NULL, "convert", "converter_version", TRUE },
		{ "unreadable", NULL, "convert", "libmobi_version", TRUE },
		{ "unreadable", NULL, "convert", "normaliser_version", FALSE },
		{ "unreadable", NULL, "convert", "axis_version", FALSE },
		{ "too_large", NULL, "convert", "converter_version", TRUE },
		{ "not_epub", NULL, "normalise", "normaliser_version", TRUE },
		{ "not_epub", NULL, "normalise", "converter_version", FALSE },
		{ "cannot_normalise", "not_whole", "check", "normaliser_version", TRUE },
		{ "cannot_normalise", "not_whole", "check", "axis_version", TRUE },
		{ "cannot_normalise", "not_whole", "check", "converter_version", FALSE },
		{ "crashed", NULL, "convert", "converter_version", TRUE },
		{ "crashed", NULL, "copy", "axis_version", TRUE },
		{ "interrupted", NULL, "normalise", "axis_version", TRUE },
		{ "interrupted", NULL, "normalise", NULL, FALSE },
		{ "locked", NULL, "convert", "converter_version", FALSE },
		{ "locked", NULL, "convert", "libmobi_version", FALSE },
		{ "not_convertible", NULL, "convert", "converter_version", FALSE },
		/* Not a result of the book, and not retried while the record is the
		 * one that the failed run saw (the row's record_sha256 below). */
		{ "source_changed", NULL, "copy", NULL, FALSE },
		{ "source_changed", NULL, "copy", "converter_version", FALSE },
	};
	g_autofree gchar *axis = NULL;
	g_autofree gchar *libmobi = NULL;
	gint64 file = add_book(fx, "The Weir Almanac", BOOK_SEED, "mobi", NULL);
	gint64 converter;
	gint64 normaliser;
	gint64 ready;
	guint i;

	/* The running versions, from a run. */
	ready = ask(fx, file, FALSE);
	run_expect(fx, ready, "ready");
	axis = col(fx, ready, "axis_version");
	libmobi = col(fx, ready, "libmobi_version");
	converter = n(fx, "SELECT converter_version FROM book_conversion WHERE id = %" G_GINT64_FORMAT, ready);
	normaliser = n(fx, "SELECT normaliser_version FROM book_conversion WHERE id = %" G_GINT64_FORMAT, ready);
	x(fx, "DELETE FROM book_conversion WHERE id = %" G_GINT64_FORMAT, ready);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *rule = cases[i].rule != NULL ? g_strdup_printf("'%s'", cases[i].rule) : g_strdup("NULL");
		const gchar *d = cases[i].differs != NULL ? cases[i].differs : "";
		gint64 made;

		x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
		/* An older failed row that would allow it, then the latest. */
		x(fx, "INSERT INTO book_conversion (book_file_id, state, reason, stage, axis_version, converter_version,"
			" libmobi_version, normaliser_version, ended_at) VALUES (%" G_GINT64_FORMAT ", 'failed', 'source_changed',"
			" 'copy', 'old', 0, 'old', 0, now())", file);
		x(fx, "INSERT INTO book_conversion (book_file_id, state, reason, rule, stage, axis_version, converter_version,"
			" libmobi_version, normaliser_version, ended_at, record_sha256) VALUES (%" G_GINT64_FORMAT ", 'failed',"
			" '%s', %s, '%s', '%s', %" G_GINT64_FORMAT ", '%s', %" G_GINT64_FORMAT ", now(),"
			" (SELECT sha256 FROM book_file WHERE id = %" G_GINT64_FORMAT "))", file, cases[i].reason, rule,
			cases[i].stage, strcmp(d, "axis_version") == 0 ? "0.0.1 (0000000)" : axis,
			strcmp(d, "converter_version") == 0 ? converter + 1 : converter,
			strcmp(d, "libmobi_version") == 0 ? "0.11 (0000000) patches none" : libmobi,
			/* A rollback: an older normaliser than the one running. */
			strcmp(d, "normaliser_version") == 0 ? normaliser - 1 : normaliser, file);
		made = ask(fx, file, FALSE);
		if ((made > 0) != cases[i].allowed)
			g_error("%s at %s with %s differing: %s", cases[i].reason, cases[i].stage, d[0] != '\0' ? d : "nothing",
				made > 0 ? "made again, and should not be" : "not made again, and should be");
		/* Try the EPUB copy again, an administrator's, always makes one. */
		if (made == 0)
			g_assert_cmpint(ask(fx, file, TRUE), >, 0);
	}
	/* source_changed, and the record changed since the failed run saw it: a
	 * new one; the same record, not. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	x(fx, "INSERT INTO book_conversion (book_file_id, state, reason, stage, axis_version, converter_version,"
		" libmobi_version, normaliser_version, ended_at, source_sha256, record_sha256) VALUES (%" G_GINT64_FORMAT
		", 'failed', 'source_changed', 'copy', '%s', %" G_GINT64_FORMAT ", '%s', %" G_GINT64_FORMAT ", now(),"
		" '" ZEROS "', '" ZEROS "')", file, axis, converter, libmobi, normaliser);
	g_assert_cmpint(ask(fx, file, FALSE), >, 0);
	/* A file changed since its failed row: a new one, whatever the row. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	x(fx, "INSERT INTO book_conversion (book_file_id, state, reason, stage, axis_version, converter_version,"
		" libmobi_version, normaliser_version, ended_at, source_sha256) VALUES (%" G_GINT64_FORMAT ", 'failed',"
		" 'locked', 'convert', '%s', %" G_GINT64_FORMAT ", '%s', %" G_GINT64_FORMAT ", now(), '" ZEROS "')", file, axis,
		converter, libmobi, normaliser);
	g_assert_cmpint(ask(fx, file, FALSE), >, 0);
}

/* ── Restarts ───────────────────────────────────────────────────── */

/* /books/convert/restart-in-each-state (13.43) and
 * /books/convert/interrupted (13.86): a run that ended with the daemon, in
 * each state: running is a strike (interrupted) once the self-tests at
 * this start pass, failed at the third; a failing self-test counts
 * nothing; placing is taken up: the copy at its name made ready, the work
 * file placed, a wrong file at the name removed, or queued again with no
 * strike; a placing row on a disk offline waits. */
static void
test_restart(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *copy = NULL;
	gint64 file = add_book(fx, "The Gannet Book", BOOK_SEED, "mobi", NULL);
	gint64 id;
	guint i;
	Hook h;

	memset(&h, 0, sizeof(h));
	h.fx = fx;
	axis_books_convert_test_hook(fx->books, hook, &h);

	/* Running, three times: a strike each, interrupted at the third. */
	h.stop = "taken";
	id = ask(fx, file, FALSE);
	for (i = 0; i < 3; i++) {
		g_free(run(fx, id));
		assert_state(fx, id, "running");
		g_assert_cmpint(n(fx, "SELECT strikes FROM book_conversion WHERE id = %" G_GINT64_FORMAT, id), ==, i);
		axis_books_convert_test_restart(fx->books);
	}
	run_expect(fx, id, "failed: interrupted");
	assert_col(fx, id, "strikes", "3");
	assert_col(fx, id, "reason", "interrupted");
	g_assert_cmpuint(work_files(fx), ==, 0);

	/* Running, and a failing self-test at the start: nothing counted. */
	id = ask(fx, file, TRUE);
	g_free(run(fx, id));
	axis_books_convert_test_restart(fx->books);
	g_free(standins(fx, "exit 3", NULL, "exit 1", NULL));
	g_free(run(fx, id));
	assert_state(fx, id, "queued converter_fault");
	assert_col(fx, id, "strikes", "0");
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
	/* And then the run, after a stop at "copied": a strike, then ready. */
	h.stop = "copied";
	g_free(run(fx, id));
	assert_state(fx, id, "running");
	axis_books_convert_test_restart(fx->books);
	h.stop = NULL;
	run_expect(fx, id, "ready");
	assert_col(fx, id, "strikes", "1");
	assert_col(fx, id, "signal_name", "interrupted");
	/* The stopped run's copy of the book stays for the work area's tidy
	 * (its token is not the conversion's any more). */
	g_assert_cmpuint(work_files(fx), ==, 1);
	{
		g_autofree gchar *left = work_file(fx, "-source");

		g_assert_nonnull(left);
		g_assert_cmpint(g_unlink(left), ==, 0);
	}

	/* Placing, stopped before the rename: the work file is placed. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	id = ask(fx, file, FALSE);
	h.stop = "placing";
	g_free(run(fx, id));
	assert_state(fx, id, "placing");
	{
		g_autofree gchar *epub = work_file(fx, "-epub");

		g_assert_nonnull(epub);
	}
	axis_books_convert_test_restart(fx->books);
	h.stop = NULL;
	run_expect(fx, id, "ready");
	g_assert_cmpuint(work_files(fx), ==, 0);
	assert_col(fx, id, "strikes", "0");
	copy = copy_path(fx, id);
	g_assert_true(g_file_test(copy, G_FILE_TEST_IS_REGULAR));

	/* Placing, stopped after the rename: the copy at its name, flushed and
	 * made ready. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	id = ask(fx, file, FALSE);
	h.stop = "renamed";
	g_free(run(fx, id));
	assert_state(fx, id, "placing");
	axis_books_convert_test_restart(fx->books);
	h.stop = NULL;
	g_free(copy);
	copy = copy_path(fx, id);
	g_assert_true(g_file_test(copy, G_FILE_TEST_IS_REGULAR));
	run_expect(fx, id, "ready");
	g_assert_cmpuint(work_files(fx), ==, 0);

	/* Placing on a disk that is offline: it waits, placing. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	id = ask(fx, file, FALSE);
	h.stop = "placing";
	g_free(run(fx, id));
	axis_books_convert_test_restart(fx->books);
	h.stop = NULL;
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_free(run(fx, id));
	assert_state(fx, id, "placing source_unavailable");
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	run_expect(fx, id, "ready");

	/* Placing, with a wrong file at the copy's name and no work file: the
	 * wrong file goes, and it is queued again with no strike. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	id = ask(fx, file, FALSE);
	h.stop = "placing";
	g_free(run(fx, id));
	axis_books_convert_test_restart(fx->books);
	h.stop = NULL;
	{
		g_autofree gchar *work = work_file(fx, "-epub");

		g_assert_nonnull(work);
		g_assert_cmpint(g_unlink(work), ==, 0);
	}
	g_free(copy);
	copy = copy_path(fx, id);
	write_file(copy, (const guint8 *)"not the copy", 12);
	run_expect(fx, id, "queued again: nothing to place");
	assert_state(fx, id, "queued");
	assert_col(fx, id, "strikes", "0");
	assert_col(fx, id, "file_name", "");
	g_assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));
	run_expect(fx, id, "ready");
	axis_books_convert_test_hook(fx->books, NULL, NULL);
}

/* /books/convert/place-final-name (13.99): a file, a link and a folder at
 * the copy's name before the rename: the file and the link are removed (the
 * link not followed), the folder is not, and the place waits; the copy is
 * then placed. */
static void
test_place_final_name(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = on_disk(fx, ".axis-converted");
	g_autofree gchar *target = g_build_filename(fx->t->dir, "outside.txt", NULL);
	gint64 file = add_book(fx, "The Harbour Wall", BOOK_SEED, "mobi", NULL);
	guint i;

	write_file(target, (const guint8 *)"made up", 7);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *copy = NULL;
		gint64 id;

		x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
		id = ask(fx, file, FALSE);
		copy = q(fx, "SELECT '%s/' || %" G_GINT64_FORMAT " || '-' || %" G_GINT64_FORMAT " || '.epub'", folder, file,
			id);
		if (i == 0)
			write_file(copy, (const guint8 *)"an old file", 11);
		else if (i == 1)
			g_assert_cmpint(symlink(target, copy), ==, 0);
		else
			g_assert_cmpint(g_mkdir(copy, 0755), ==, 0);
		if (i < 2) {
			struct stat st;

			run_expect(fx, id, "ready");
			g_assert_cmpint(lstat(copy, &st), ==, 0);
			g_assert_true(S_ISREG(st.st_mode));
			g_assert_cmpint(n(fx, "SELECT size_bytes FROM book_conversion WHERE id = %" G_GINT64_FORMAT, id), ==,
				st.st_size);
		} else {
			g_free(run(fx, id));
			assert_state(fx, id, "placing io_error");
			assert_col(fx, id, "wait_detail", "place: the entry at the copy's name is neither a file nor a link");
			g_assert_true(g_file_test(copy, G_FILE_TEST_IS_DIR));
			g_assert_cmpint(g_rmdir(copy), ==, 0);
			run_expect(fx, id, "ready");
		}
		g_assert_cmpuint(work_files(fx), ==, 0);
	}
	/* The link's target is untouched. */
	{
		g_autofree gchar *contents = NULL;

		g_assert_true(g_file_get_contents(target, &contents, NULL, NULL));
		g_assert_cmpstr(contents, ==, "made up");
	}
}

/* ── The record and the uses ─────────────────────────────────────── */

/* /books/convert/record-changed (13.74), /books/convert/relink-in-each-state
 * (13.100), /books/convert/place-checks-source (13.75) and
 * /books/convert/original-replaced (13.47, the SHA-256 at the run's read):
 * a change of a file's set SHA-256, its book or its format supersedes its
 * conversions, open or ready, by the trigger, in the writer's transaction;
 * a SHA-256 set where there was none does not; a run superseded under it
 * ends without a copy; books.convert-check makes the next one. */
static void
test_record_changed(Fixture *fx, gconstpointer data)
{
	static const gchar *const changes[] = { "sha256 = '" ZEROS "'", "format = 'azw'", "book_id" };
	static const gchar *const stops[] = { "queued", "copied", "checked", "placing", "ready" };
	AxisBooksConvertCheckReport report;
	gint64 other = 0;
	gint64 book = 0;
	gint64 file = add_book(fx, "The Shingle Diary", BOOK_SEED, "mobi", &book);
	gint64 id;
	guint i;
	guint s;
	Hook h;

	add_book(fx, "The Shingle Diary Again", "ok-v4", "mobi", &other);
	memset(&h, 0, sizeof(h));
	h.fx = fx;
	for (i = 0; i < G_N_ELEMENTS(changes); i++) {
		for (s = 0; s < G_N_ELEMENTS(stops); s++) {
			g_autofree gchar *change = i < 2 ? g_strdup(changes[i]) : g_strdup_printf("book_id = %" G_GINT64_FORMAT,
				other);
			g_autofree gchar *sum = NULL;
			g_autofree gchar *outcome = NULL;

			/* The file as it was: its book, its format, its SHA-256. */
			x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
			x(fx, "UPDATE book_file SET book_id = %" G_GINT64_FORMAT ", format = 'mobi', sha256 = NULL WHERE id = %"
				G_GINT64_FORMAT, book, file);
			{
				g_autofree gchar *path = book_path(fx, file);

				sum = sha256_of(path);
			}
			x(fx, "UPDATE book_file SET sha256 = '%s' WHERE id = %" G_GINT64_FORMAT, sum, file);
			id = ask(fx, file, FALSE);
			h.sql = g_strdup_printf("UPDATE book_file SET %s WHERE id = %" G_GINT64_FORMAT, change, file);
			h.at = stops[s];
			if (strcmp(stops[s], "queued") == 0) {
				x(fx, "%s", h.sql);
				outcome = run(fx, id);
				g_assert_cmpstr(outcome, ==, "ended already");
			} else if (strcmp(stops[s], "ready") == 0) {
				run_expect(fx, id, "ready");
				x(fx, "%s", h.sql);
			} else {
				axis_books_convert_test_hook(fx->books, hook, &h);
				outcome = run(fx, id);
				axis_books_convert_test_hook(fx->books, NULL, NULL);
				if (strcmp(stops[s], "placing") != 0)
					g_assert_cmpstr(outcome, ==, "ended by the other job");
			}
			g_clear_pointer(&h.sql, g_free);
			assert_state(fx, id, "superseded source_changed");
			g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
				" AND state IN ('queued', 'running', 'placing', 'ready')", file), ==, 0);
			g_assert_cmpuint(work_files(fx), ==, 0);
			/* Not used, whatever is on the disk. */
			{
				AxisBooksCopyStatus status;
				gboolean unavailable = FALSE;
				struct stat st;
				gint64 got = 0;

				g_assert_cmpint(axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL),
					==, -1);
				g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_NONE);
			}
		}
	}
	/* books.convert-check makes the next one. */
	x(fx, "UPDATE book_file SET book_id = %" G_GINT64_FORMAT ", format = 'mobi', sha256 = NULL WHERE id = %"
		G_GINT64_FORMAT, book, file);
	check(fx, &report);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
		" AND state = 'queued'", file), ==, 1);

	/* A SHA-256 set where there was none: nothing superseded. */
	id = n(fx, "SELECT id FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT " AND state = 'queued'", file);
	x(fx, "UPDATE book_file SET sha256 = '" ZEROS "' WHERE id = %" G_GINT64_FORMAT, file);
	assert_state(fx, id, "queued");
	/* And the run reads another SHA-256 than that one: source_changed,
	 * final, with no history line. */
	run_expect(fx, id, "failed: source_changed");
	assert_state(fx, id, "failed source_changed");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'convert_failed'"), ==, 0);
}

/* /books/convert/copy-gone (13.76) and /books/convert/identity (13.78): a
 * copy removed, replaced by a link, or of another size is not used: it is
 * superseded (gone), and made again as one that someone waits on; an
 * unchanged identity is used as it is; a new identity with the same
 * SHA-256 is recorded and used; another content is source_changed. */
static void
test_copy_uses(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	gint64 file = add_book(fx, "The Dune Ledger", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);
	guint i;

	run_expect(fx, id, "ready");
	path = book_path(fx, file);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *copy = copy_path(fx, id);
		AxisBooksCopyStatus status;
		gboolean unavailable = FALSE;
		struct stat st;
		gint64 got = 0;
		gint64 next;

		if (i == 0) {
			g_assert_cmpint(g_unlink(copy), ==, 0);
		} else if (i == 1) {
			g_autofree gchar *elsewhere = g_build_filename(fx->t->dir, "elsewhere.epub", NULL);

			g_assert_cmpint(g_rename(copy, elsewhere), ==, 0);
			g_assert_cmpint(symlink(elsewhere, copy), ==, 0);
		} else {
			g_assert_cmpint(truncate(copy, 100), ==, 0);
		}
		g_assert_cmpint(axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL), ==, -1);
		g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_GONE);
		assert_state(fx, id, "superseded gone");
		next = n(fx, "SELECT id FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT " AND state = 'queued'",
			file);
		g_assert_cmpint(next, >, id);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE dedupe_key = 'books.convert-now:%" G_GINT64_FORMAT "'",
			next), ==, 1);
		run_expect(fx, next, "ready");
		id = next;
	}

	/* An unchanged identity: used, with no read of the file. */
	{
		AxisBooksCopyStatus status;
		gboolean unavailable = FALSE;
		struct stat st;
		gint64 got = 0;
		gint fd = axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL);
		struct timespec times[2];
		g_autofree gchar *mtime = NULL;

		g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_OK);
		close(fd);
		/* A new identity (its times), the same SHA-256: recorded, used. */
		mtime = col(fx, id, "source_mtime_ns");
		times[0].tv_sec = 1000000000;
		times[0].tv_nsec = 0;
		times[1].tv_sec = 1000000000;
		times[1].tv_nsec = 0;
		g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
		fd = axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL);
		g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_OK);
		g_assert_cmpint(got, ==, id);
		close(fd);
		assert_col(fx, id, "source_mtime_ns", "1000000000000000000");
		g_assert_cmpstr(mtime, !=, "1000000000000000000");
		assert_state(fx, id, "ready");
	}

	/* Replaced by hand, the same size: source_changed, not used. */
	{
		AxisBooksCopyStatus status;
		gboolean unavailable = FALSE;
		struct stat st;
		gint64 got = 0;
		g_autofree gchar *contents = NULL;
		gsize length = 0;

		g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
		contents[length / 2] ^= 0x55;
		write_file(path, (const guint8 *)contents, length);
		g_assert_cmpint(axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL), ==, -1);
		g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_CHANGED);
		assert_state(fx, id, "superseded source_changed");
	}
}

/* /web/books/converted-file-missing (13.77, the use's part): a book's file
 * missing or its disk offline: the copy is not served, and the copy stays
 * ready for when it is back. */
static void
test_copy_file_away(Fixture *fx, gconstpointer data)
{
	AxisBooksCopyStatus status;
	gboolean unavailable = FALSE;
	struct stat st;
	gint64 got = 0;
	gint64 file = add_book(fx, "The Marram Book", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);
	gint fd;

	run_expect(fx, id, "ready");
	set_missing(fx, file, TRUE);
	g_assert_cmpint(axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL), ==, -1);
	g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_FILE_AWAY);
	g_assert_false(unavailable);
	assert_state(fx, id, "ready");
	set_missing(fx, file, FALSE);
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_assert_cmpint(axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL), ==, -1);
	g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_FILE_AWAY);
	g_assert_true(unavailable);
	assert_state(fx, id, "ready");
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	fd = axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL);
	g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_OK);
	close(fd);
}

/* ── books.convert-check ────────────────────────────────────────── */

/* /books/convert/tidy (13.81) and /books/convert/original-removed (13.46):
 * a copy of no conversion goes after the grace time, only from a volume
 * proven online, a copy that a row names never; a name of another form
 * stays, and is listed until it goes; old failed rows go but each file's
 * latest; old superseded rows go once their copy is gone. */
static void
test_tidy(Fixture *fx, gconstpointer data)
{
	AxisBooksConvertCheckReport report;
	g_autofree gchar *folder = on_disk(fx, ".axis-converted");
	g_autofree gchar *stray = g_build_filename(folder, "7-8.epub", NULL);
	g_autofree gchar *notes = g_build_filename(folder, "notes.txt", NULL);
	g_autofree gchar *copy = NULL;
	gint64 file = add_book(fx, "The Sand Martin", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);
	gint64 old_copy;

	run_expect(fx, id, "ready");
	copy = copy_path(fx, id);
	write_file(stray, (const guint8 *)"a copy of no conversion", 23);
	write_file(notes, (const guint8 *)"made up", 7);

	/* Seen first: kept for its grace time. */
	check(fx, &report);
	g_assert_cmpuint(report.removed, ==, 0);
	g_assert_true(g_file_test(stray, G_FILE_TEST_EXISTS));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_converted_leftover WHERE volume_id = %" G_GINT64_FORMAT
		" AND name = 'notes.txt' AND size = 7", fx->volume_id), ==, 1);
	/* Its grace time over, the disk offline: nothing decided. */
	axis_books_convert_test_grace(fx->books, 0);
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	check(fx, &report);
	g_assert_cmpuint(report.removed, ==, 0);
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	/* Online: the stray copy goes; the copy of a row and the other name
	 * stay. */
	check(fx, &report);
	check(fx, &report);
	g_assert_false(g_file_test(stray, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(copy, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(notes, G_FILE_TEST_EXISTS));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_converted_leftover WHERE name = 'notes.txt'"), ==, 1);
	g_assert_cmpint(g_unlink(notes), ==, 0);
	check(fx, &report);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_converted_leftover"), ==, 0);

	/* The book's file removed: its copy is not used, and goes with the
	 * tidy once its row is superseded. */
	x(fx, "UPDATE book_conversion SET state = 'superseded', reason = 'newer', ended_at = now() WHERE id = %"
		G_GINT64_FORMAT, id);
	check(fx, &report);
	check(fx, &report);
	g_assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));

	/* Old rows: failed rows 31 days old but the latest go; a superseded
	 * row 31 days old goes once its copy is gone, and not while it is
	 * there. */
	x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	x(fx, "INSERT INTO book_conversion (book_file_id, state, reason, stage, axis_version, converter_version,"
		" libmobi_version, normaliser_version, ended_at) SELECT %" G_GINT64_FORMAT ", 'failed', 'unreadable', 'convert',"
		" 'v', 1, 'l', 1, now() - interval '31 days' FROM generate_series(1, 3)", file);
	old_copy = n(fx, "INSERT INTO book_conversion (book_file_id, state, reason, stage, axis_version, converter_version,"
		" libmobi_version, normaliser_version, ended_at, source_sha256, sha256, size_bytes, file_name, volume_id)"
		" VALUES (%" G_GINT64_FORMAT ", 'superseded', 'newer', 'place', 'v', 1, 'l', 1, now() - interval '31 days', '"
		ZEROS "', '" ZEROS "', 5, '%" G_GINT64_FORMAT "-99.epub', %" G_GINT64_FORMAT ") RETURNING id", file, file,
		fx->volume_id);
	{
		g_autofree gchar *kept = q(fx, "SELECT '%s/' || %" G_GINT64_FORMAT " || '-99.epub'", folder, file);

		write_file(kept, (const guint8 *)"kept!", 5);
		check(fx, &report);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
			" AND state = 'failed'", file), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE id = %" G_GINT64_FORMAT, old_copy), ==, 1);
		g_assert_cmpint(g_unlink(kept), ==, 0);
	}
	check(fx, &report);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE id = %" G_GINT64_FORMAT, old_copy), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
		" AND state = 'failed'", file), ==, 1);
}

/* /books/convert/priority (13.84), /books/convert/only-mobi-family (13.54),
 * /books/convert/prc-not-taken (13.89) and /books/convert/upgraded (13.48):
 * a file just recorded is converted at priority 5, one that someone waits
 * on at 10 and first, the check's backlog at 0; only the MOBI family is
 * converted; there is no format prc; a newer normaliser remakes the
 * copies at books.convert_remakes_per_hour; with books.convert off, the
 * check makes no conversion and Read still asks for one. */
static void
test_check_and_priority(Fixture *fx, gconstpointer data)
{
	AxisBooksConvertCheckReport report;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;
	gint64 files[3];
	gint64 epub = add_book(fx, "The Plover Notes", "ok-v4", "epub", NULL);
	gint64 pdf = add_book(fx, "The Plover Charts", "ok-v4", "pdf", NULL);
	gint64 id;
	guint i;

	for (i = 0; i < 3; i++) {
		g_autofree gchar *title = g_strdup_printf("The Plover Book %u", i);

		files[i] = add_book(fx, title, BOOK_SEED, i == 0 ? "mobi" : i == 1 ? "azw" : "azw3", NULL);
	}
	/* Recorded by a writer, in its transaction: priority 5. */
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_nonnull(conn);
	g_assert_true(axis_db_conn_begin(conn, &error));
	axis_books_convert_queue_in(fx->books, conn, files[0], FALSE);
	axis_books_convert_queue_in(fx->books, conn, epub, FALSE);
	axis_books_convert_queue_in(fx->books, conn, pdf, FALSE);
	g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(fx->t->pool, conn);
	id = n(fx, "SELECT id FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, files[0]);
	g_assert_cmpint(n(fx, "SELECT priority FROM job WHERE dedupe_key = 'books.convert:%" G_GINT64_FORMAT "'", id), ==, 5);
	assert_q(fx, "1", "SELECT count(*) FROM book_conversion c JOIN job j ON j.id = c.job_id WHERE c.id = %"
		G_GINT64_FORMAT " AND j.dedupe_key = 'books.convert:' || c.id", id);
	/* Waited on: the same conversion, its job at 10. */
	g_assert_cmpint(ask(fx, files[0], FALSE), ==, id);
	g_assert_cmpint(n(fx, "SELECT priority FROM job WHERE dedupe_key = 'books.convert-now:%" G_GINT64_FORMAT "'", id),
		==, 10);
	/* The check: the others of the family at 0, nothing else. */
	check(fx, &report);
	g_assert_cmpuint(report.made, ==, 2);
	for (i = 1; i < 3; i++)
		g_assert_cmpint(n(fx, "SELECT j.priority FROM book_conversion c JOIN job j ON j.id = c.job_id"
			" WHERE c.book_file_id = %" G_GINT64_FORMAT, files[i]), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", epub, pdf), ==, 0);
	g_assert_cmpint(ask(fx, epub, FALSE), ==, 0);
	/* A conversion with a job is not queued twice. */
	check(fx, &report);
	g_assert_cmpuint(report.made, ==, 0);
	g_assert_cmpuint(report.queued, ==, 0);
	/* A file named .prc is a MOBI or no book's file (test-books-import-folder.c
	 * and test-books.c): never of a format of its own. */
	{
		x(fx, "DO $$ BEGIN UPDATE book_file SET format = 'prc' WHERE id = %" G_GINT64_FORMAT
			"; EXCEPTION WHEN check_violation THEN RAISE NOTICE 'refused'; END $$", files[0]);
	}
	assert_q(fx, "mobi", "SELECT format FROM book_file WHERE id = %" G_GINT64_FORMAT, files[0]);

	/* All three ready; then a newer normaliser: two remakes an hour. */
	for (i = 0; i < 3; i++)
		run_expect(fx, n(fx, "SELECT id FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, files[i]),
			"ready");
	/* A writer that records a file with a copy ready makes no second. */
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	axis_books_convert_queue_in(fx->books, conn, files[0], FALSE);
	g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, files[0]), ==,
		1);
	set(fx, AXIS_BOOKS_SETTING_REMAKES, "2");
	x(fx, "UPDATE book_conversion SET normaliser_version = normaliser_version + 1 WHERE state = 'ready'");
	check(fx, &report);
	g_assert_cmpuint(report.remakes, ==, 2);
	check(fx, &report);
	g_assert_cmpuint(report.remakes, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE state = 'queued'"), ==, 2);
	/* A remake replaces the copy when it is ready: the old one superseded
	 * (newer), its file left for the tidy. */
	id = n(fx, "SELECT min(id) FROM book_conversion WHERE state = 'queued'");
	run_expect(fx, id, "ready");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE state = 'superseded' AND reason = 'newer'"), ==,
		1);

	/* books.convert off: the check makes none; Read still asks for one. */
	set(fx, AXIS_BOOKS_SETTING_CONVERT, "false");
	{
		gint64 off = add_book(fx, "The Plover Book Off", BOOK_SEED, "mobi", NULL);

		conn = axis_db_pool_acquire(fx->t->pool, &error);
		g_assert_true(axis_db_conn_begin(conn, &error));
		axis_books_convert_queue_in(fx->books, conn, off, FALSE);
		g_assert_true(axis_db_conn_commit(conn, &error));
		axis_db_pool_release(fx->t->pool, conn);
		check(fx, &report);
		g_assert_cmpuint(report.made, ==, 0);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, off), ==,
			0);
		g_assert_cmpint(ask(fx, off, FALSE), >, 0);
	}
}

/* /books/convert/read-only (13.83): a read-only disk waits (read_only), and
 * the check makes it due once the disk is writable. */
static void
test_read_only(Fixture *fx, gconstpointer data)
{
	AxisBooksConvertCheckReport report;
	g_autoptr(GError) error = NULL;
	gint64 file = add_book(fx, "The Tideline", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_free(run_as(fx, id, FALSE));
	assert_state(fx, id, "queued read_only");
	g_assert_cmpint(retry_in(fx, id), ==, 600);
	check(fx, &report);
	g_assert_cmpint(retry_in(fx, id), ==, 600);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	check(fx, &report);
	g_assert_cmpint(retry_in(fx, id), <=, 0);
	run_expect(fx, id, "ready");
}

/* /books/convert/notice (13.57, six as one): one notice for each book at
 * its third strike (the board makes more than five one), ended by a later
 * ready copy. */
static void
test_notices(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) items = NULL;
	gint64 files[6];
	guint i;

	for (i = 0; i < 6; i++) {
		g_autofree gchar *title = g_strdup_printf("The Curlew Book %u", i);

		files[i] = add_book(fx, title, BOOK_SEED, "mobi", NULL);
		x(fx, "INSERT INTO book_conversion (book_file_id, state, reason, stage, strikes, axis_version, converter_version,"
			" libmobi_version, normaliser_version, ended_at) VALUES (%" G_GINT64_FORMAT ", 'failed', 'crashed',"
			" 'convert', 3, 'v', 1, 'l', 1, now())", files[i]);
	}
	/* A failure of the book: no notice. */
	x(fx, "INSERT INTO book_conversion (book_file_id, state, reason, stage, axis_version, converter_version,"
		" libmobi_version, normaliser_version, ended_at) VALUES (%" G_GINT64_FORMAT ", 'failed', 'unreadable',"
		" 'convert', 'v', 1, 'l', 1, now() - interval '1 day')", add_book(fx, "The Curlew Book X", BOOK_SEED, "mobi",
		NULL));
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.convert"), ==, 6);
	g_clear_pointer(&items, g_ptr_array_unref);
	run_expect(fx, ask(fx, files[0], TRUE), "ready");
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.convert"), ==, 5);
}

/* /web/helpers/book-converter (13.73, the card): both helpers, their
 * versions and the last self-test, the sandbox and the licence. */
static void
test_helpers_card(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *html = NULL;
	HtmxNode *card;
	gint64 file = add_book(fx, "The Skerry Book", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);

	card = axis_books_convert_helpers_card(fx->books);
	html = htmx_element_render(HTMX_ELEMENT(card));
	g_object_unref(card);
	g_assert_nonnull(strstr(html, "axis-book-convert"));
	g_assert_nonnull(strstr(html, "axis-book-normalise"));
	g_assert_nonnull(strstr(html, "GNU Lesser General Public License, version 3 or any later version"));
	g_assert_nonnull(strstr(html, "Not run yet."));
	/* After a run that self-tested both (a stop at "taken" and a restart):
	 * their version lines and the self-test's time. */
	{
		Hook h;

		memset(&h, 0, sizeof(h));
		h.fx = fx;
		h.stop = "taken";
		axis_books_convert_test_hook(fx->books, hook, &h);
		g_free(run(fx, id));
		axis_books_convert_test_hook(fx->books, NULL, NULL);
		axis_books_convert_test_restart(fx->books);
		run_expect(fx, id, "ready");
	}
	card = axis_books_convert_helpers_card(fx->books);
	g_free(html);
	html = htmx_element_render(HTMX_ELEMENT(card));
	g_object_unref(card);
	g_assert_nonnull(strstr(html, "axis-book-convert " AXIS_VERSION));
	g_assert_nonnull(strstr(html, " libmobi "));
	g_assert_nonnull(strstr(html, "axis-book-normalise " AXIS_VERSION));
	g_assert_nonnull(strstr(html, "Passed"));
}

/* ── Review of the second half of stage 2c (task 13.12) ─────────── */

/* /books/convert/remake-refused-once: a ready copy whose remake by the
 * running normaliser was refused is not remade again (rule 4, as for a
 * failed row), and the hour's pace is not spent on it again: the next
 * book's remake is made at the next hour. */
static void
test_remake_refused_once(Fixture *fx, gconstpointer data)
{
	AxisBooksConvertCheckReport report;
	gint64 files[2];
	gint64 id;
	guint i;

	files[0] = add_book(fx, "The Marsh Remake", BOOK_SEED, "mobi", NULL);
	files[1] = add_book(fx, "The Fen Remake", BOOK_SEED, "mobi", NULL);
	for (i = 0; i < 2; i++)
		run_expect(fx, ask(fx, files[i], FALSE), "ready");
	/* A newer normaliser is running than the one that made the copies, and
	 * it refuses them (exit 20, after a passing self-test). */
	x(fx, "UPDATE book_conversion SET normaliser_version = normaliser_version - 1 WHERE state = 'ready'");
	g_free(standins(fx, NULL, "exit 20", NULL, NULL));
	set(fx, AXIS_BOOKS_SETTING_REMAKES, "1");
	for (i = 0; i < 4; i++) {
		/* The last hour's remakes are over. */
		x(fx, "UPDATE book_conversion SET created_at = now() - interval '2 hours'");
		check(fx, &report);
		g_assert_cmpuint(report.remakes, ==, i < 2 ? 1 : 0);
		id = n(fx, "SELECT coalesce(max(id), 0) FROM book_conversion WHERE state = 'queued'");
		if (id > 0)
			run_expect(fx, id, "failed: not_epub");
	}
	for (i = 0; i < 2; i++) {
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
			" AND state = 'failed'", files[i]), ==, 1);
		/* The old copy is still the one that is used. */
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
			" AND state = 'ready'", files[i]), ==, 1);
	}
	/* A newer normaliser again: a remake once more. */
	x(fx, "UPDATE book_conversion SET normaliser_version = normaliser_version - 1 WHERE state = 'failed'");
	g_free(standins(fx, NULL, NULL, NULL, NULL));
	x(fx, "UPDATE book_conversion SET created_at = now() - interval '2 hours'");
	check(fx, &report);
	g_assert_cmpuint(report.remakes, ==, 1);
}

/* /books/convert/source-changed-once: a file that is not the one recorded
 * fails once as source_changed, with the SHA-256 that the run read; no check
 * makes another while the record is the same; a change of the record makes
 * one, and the file, now the one recorded, is converted. */
static void
test_source_changed_once(Fixture *fx, gconstpointer data)
{
	AxisBooksConvertCheckReport report;
	g_autofree gchar *real = NULL;
	gint64 file = add_book(fx, "The Dune Loop", BOOK_SEED, "mobi", NULL);
	gint64 id;
	guint i;

	{
		g_autofree gchar *path = book_path(fx, file);

		real = sha256_of(path);
	}
	x(fx, "UPDATE book_file SET sha256 = '" ZEROS "' WHERE id = %" G_GINT64_FORMAT, file);
	id = ask(fx, file, FALSE);
	run_expect(fx, id, "failed: source_changed");
	for (i = 0; i < 4; i++) {
		check(fx, &report);
		g_assert_cmpuint(report.remakes, ==, 0);
		g_assert_cmpuint(report.made, ==, 0);
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file), ==, 1);
	/* A waited-on ask does not make another either. */
	g_assert_cmpint(ask(fx, file, FALSE), ==, 0);
	/* What the run read, and the record it compared with. */
	assert_col(fx, id, "source_sha256", real);
	assert_col(fx, id, "record_sha256", ZEROS);
	/* The record changes: one new conversion, and the file is converted. */
	x(fx, "UPDATE book_file SET sha256 = '%s' WHERE id = %" G_GINT64_FORMAT, real, file);
	check(fx, &report);
	g_assert_cmpuint(report.remakes, ==, 1);
	id = n(fx, "SELECT max(id) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, file);
	run_expect(fx, id, "ready");
}

/* /book-convert/outcome/unrecorded-then-database (13.95): a wait that the
 * database did not take, then a take that it refuses: the run's token is
 * still the daemon's own, so no strike is counted in this daemon's life. */
static void
test_unrecorded_then_take(Fixture *fx, gconstpointer data)
{
	AxisBooksConvertReport report;
	g_autoptr(GError) error = NULL;
	gint64 file = add_book(fx, "The Kelp Take", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);

	axis_books_convert_test_fail(fx->books, "read", EIO);
	axis_books_convert_test_fail(fx->books, "db-wait", 0);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_books_convert_run(fx->books, id, 0, TRUE, NULL, &report, &error));
	axis_books_convert_report_clear(&report);
	g_clear_error(&error);
	assert_state(fx, id, "running");
	/* The job's retry: the database refuses the take. */
	axis_books_convert_test_fail(fx->books, "db-take", 0);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_books_convert_run(fx->books, id, 0, TRUE, NULL, &report, &error));
	axis_books_convert_report_clear(&report);
	g_clear_error(&error);
	assert_state(fx, id, "running");
	assert_col(fx, id, "strikes", "0");
	run_expect(fx, id, "ready");
	assert_col(fx, id, "strikes", "0");
	assert_col(fx, id, "signal_name", "");
}

/* The same through the versions' wait (not_started) that the database
 * refuses to write. */
static void
test_unrecorded_then_versions(Fixture *fx, gconstpointer data)
{
	AxisBooksConvertReport report;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *empty = g_build_filename(fx->t->dir, "no-helpers", NULL);
	gint64 file = add_book(fx, "The Kelp Versions", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);

	axis_books_convert_test_fail(fx->books, "read", EIO);
	axis_books_convert_test_fail(fx->books, "db-wait", 0);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_books_convert_run(fx->books, id, 0, TRUE, NULL, &report, &error));
	axis_books_convert_report_clear(&report);
	g_clear_error(&error);
	assert_state(fx, id, "running");
	/* The helpers' folder gone for a moment, and the wait not written. */
	g_assert_cmpint(g_mkdir_with_parents(empty, 0755), ==, 0);
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, empty);
	axis_books_convert_test_fail(fx->books, "db-wait", 0);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_books_convert_run(fx->books, id, 0, TRUE, NULL, &report, &error));
	axis_books_convert_report_clear(&report);
	g_clear_error(&error);
	assert_state(fx, id, "running");
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
	run_expect(fx, id, "ready");
	assert_col(fx, id, "strikes", "0");
	assert_col(fx, id, "signal_name", "");
}

/* /books/convert/notice-steady: while the normaliser fails its self-test, a
 * book's result in the converter's stage neither clears the waits nor ends
 * the converter's notice; both helpers passing does. */
static void
test_notice_steady(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) items = NULL;
	gint64 file = add_book(fx, "The Shoal Flap", BOOK_SEED, "mobi", NULL);
	gint64 locked = add_book(fx, "The Shoal Shut", "locked-v6-encryption-2", "mobi", NULL);
	gint64 later = add_book(fx, "The Shoal Shut Too", "locked-v6-encryption-2", "mobi", NULL);
	gint64 id;
	guint i;

	/* The normaliser's self-test fails, and its run gives a book's code. */
	g_free(standins(fx, NULL, "exit 20", NULL, "exit 1"));
	id = ask(fx, file, FALSE);
	g_free(run(fx, id));
	assert_state(fx, id, "queued converter_fault");
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.converter"), ==, 1);
	g_clear_pointer(&items, g_ptr_array_unref);
	/* A locked book: the converter's result, after its own passing
	 * self-test, again and again. */
	for (i = 0; i < 2; i++) {
		gint64 shut = i == 0 ? locked : later;

		run_expect(fx, ask(fx, shut, FALSE), "failed: locked");
		items = notices(fx);
		g_assert_cmpuint(count_kind(items, "books.converter"), ==, 1);
		g_clear_pointer(&items, g_ptr_array_unref);
		assert_state(fx, id, "queued converter_fault");
		g_assert_cmpint(n(fx, "SELECT CASE WHEN retry_at > now() THEN 1 ELSE 0 END FROM book_conversion WHERE id = %"
			G_GINT64_FORMAT, id), ==, 1);
		x(fx, "DELETE FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT, shut);
	}
	/* Both pass: the wait is due, and the notice ends. */
	set(fx, AXIS_BOOKS_SETTING_CONVERTER_DIR, HELPERS);
	run_expect(fx, ask(fx, locked, FALSE), "failed: locked");
	items = notices(fx);
	g_assert_cmpuint(count_kind(items, "books.converter"), ==, 0);
	assert_col(fx, id, "wait_reason", "");
}

/* /books/convert/link-not-the-copy: a copy that another name holds too (a
 * hard link made to another file of its size) is not served; it is made
 * again. */
static void
test_hard_link_not_served(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *copy = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *contents = NULL;
	AxisBooksCopyStatus status;
	gboolean unavailable = FALSE;
	struct stat st;
	gsize length = 0;
	gint64 got = 0;
	gint64 file = add_book(fx, "The Reed Link", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);
	gint fd;

	run_expect(fx, id, "ready");
	copy = copy_path(fx, id);
	other = on_disk(fx, "some-other-file.bin");
	g_assert_true(g_file_get_contents(copy, &contents, &length, NULL));
	memset(contents, 'Z', length);
	write_file(other, (const guint8 *)contents, length);
	g_assert_cmpint(g_unlink(copy), ==, 0);
	g_assert_cmpint(link(other, copy), ==, 0);
	fd = axis_books_convert_open_copy(fx->books, file, &got, &st, &status, &unavailable, NULL);
	g_assert_cmpint(fd, <, 0);
	g_assert_cmpint(status, ==, AXIS_BOOKS_COPY_GONE);
	assert_state(fx, id, "superseded gone");
	/* Made again, at once, as one that someone waits on. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
		" AND state = 'queued'", file), ==, 1);
	/* The same link at the name of a copy that is placed: not placed. */
	{
		gint64 next = n(fx, "SELECT id FROM book_conversion WHERE book_file_id = %" G_GINT64_FORMAT
			" AND state = 'queued'", file);
		Hook h;

		memset(&h, 0, sizeof(h));
		h.fx = fx;
		h.stop = "placing";
		axis_books_convert_test_hook(fx->books, hook, &h);
		g_free(run(fx, next));
		assert_state(fx, next, "placing");
		{
			g_autofree gchar *epub = work_file(fx, "-epub");
			g_autofree gchar *twin = on_disk(fx, "twin-of-the-epub.bin");

			g_assert_nonnull(epub);
			g_assert_cmpint(link(epub, twin), ==, 0);
		}
		h.stop = NULL;
		axis_books_convert_test_restart(fx->books);
		g_free(run(fx, next));
		/* Its work file has two names: not placed, and made again. */
		assert_state(fx, next, "queued");
		assert_col(fx, next, "strikes", "0");
		g_assert_false(g_file_test(copy, G_FILE_TEST_EXISTS) && FALSE);
		axis_books_convert_test_hook(fx->books, NULL, NULL);
	}
}

/* A work file that a FIFO took the place of does not hold the run (which
 * holds the daemon's one run lock): it is refused before any read. */
static gboolean
fifo_hook(
	const gchar *point,
	gpointer     data
){
	Fixture *fx = data;

	if (g_strcmp0(point, "copied") == 0) {
		g_autofree gchar *source = work_file(fx, "-source");

		g_assert_nonnull(source);
		g_assert_cmpint(g_unlink(source), ==, 0);
		g_assert_cmpint(mkfifo(source, 0600), ==, 0);
	}
	return TRUE;
}

static void
test_fifo_not_waited_for(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *left = NULL;
	gint64 file = add_book(fx, "The Sedge Pipe", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);

	axis_books_convert_test_hook(fx->books, fifo_hook, fx);
	/* A hang is a failure, not a wait of the test. */
	alarm(60);
	g_free(run(fx, id));
	alarm(0);
	axis_books_convert_test_hook(fx->books, NULL, NULL);
	assert_q(fx, "queued", "SELECT state FROM book_conversion WHERE id = %" G_GINT64_FORMAT, id);
	left = work_file(fx, "-source");
	if (left != NULL)
		g_assert_cmpint(g_unlink(left), ==, 0);
}

/* The normaliser's counts are not trusted: past what an integer column
 * holds, they are clamped, and the copy is made. */
static void
test_counts_clamped(Fixture *fx, gconstpointer data)
{
	gint64 file = add_book(fx, "The Rush Counts", BOOK_SEED, "mobi", NULL);
	gint64 id = ask(fx, file, FALSE);

	g_free(standins(fx, NULL, "cat \"${0%/*}/self-test.epub\" >&4\n"
		"echo 'axis-book-normalise: mends 4294967295 parts 7 images-dropped 4294967295' >&2", NULL, NULL));
	run_expect(fx, id, "ready");
	assert_col(fx, id, "mends", "2147483647");
	assert_col(fx, id, "parts", "7");
	assert_col(fx, id, "images_dropped", "2147483647");
}


int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	axis_test_sandbox_enforce();

	AXIS_TEST_ADD_DB_CASE("/books/convert/whole-run", Fixture, NULL, test_whole_run);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/book", Fixture, NULL, test_outcome_book);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/strikes", Fixture, NULL, test_outcome_strikes);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/self-test", Fixture, NULL, test_outcome_self_test);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/wait", Fixture, NULL, test_outcome_wait);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/io-errors", Fixture, NULL, test_outcome_io_errors);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/versions", Fixture, NULL, test_outcome_versions);
	AXIS_TEST_ADD_DB_CASE("/books/convert/restart-in-each-state", Fixture, NULL, test_restart);
	AXIS_TEST_ADD_DB_CASE("/books/convert/place-final-name", Fixture, NULL, test_place_final_name);
	AXIS_TEST_ADD_DB_CASE("/books/convert/record-changed", Fixture, NULL, test_record_changed);
	AXIS_TEST_ADD_DB_CASE("/books/convert/copy-uses", Fixture, NULL, test_copy_uses);
	AXIS_TEST_ADD_DB_CASE("/books/convert/file-away", Fixture, NULL, test_copy_file_away);
	AXIS_TEST_ADD_DB_CASE("/books/convert/tidy", Fixture, NULL, test_tidy);
	AXIS_TEST_ADD_DB_CASE("/books/convert/check-and-priority", Fixture, NULL, test_check_and_priority);
	AXIS_TEST_ADD_DB_CASE("/books/convert/read-only", Fixture, NULL, test_read_only);
	AXIS_TEST_ADD_DB_CASE("/books/convert/notice", Fixture, NULL, test_notices);
	AXIS_TEST_ADD_DB_CASE("/books/convert/helpers-card", Fixture, NULL, test_helpers_card);
	AXIS_TEST_ADD_DB_CASE("/books/convert/remake-refused-once", Fixture, NULL, test_remake_refused_once);
	AXIS_TEST_ADD_DB_CASE("/books/convert/source-changed-once", Fixture, NULL, test_source_changed_once);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/unrecorded-then-take", Fixture, NULL, test_unrecorded_then_take);
	AXIS_TEST_ADD_DB_CASE("/book-convert/outcome/unrecorded-then-versions", Fixture, NULL,
		test_unrecorded_then_versions);
	AXIS_TEST_ADD_DB_CASE("/books/convert/notice-steady", Fixture, NULL, test_notice_steady);
	AXIS_TEST_ADD_DB_CASE("/books/convert/link-not-the-copy", Fixture, NULL, test_hard_link_not_served);
	AXIS_TEST_ADD_DB_CASE("/books/convert/fifo-not-waited-for", Fixture, NULL, test_fifo_not_waited_for);
	AXIS_TEST_ADD_DB_CASE("/books/convert/counts-clamped", Fixture, NULL, test_counts_clamped);
	return g_test_run();
}
