/*
 * test-db-check.c - axisd --check-database: each kind of finding, what is
 * not looked at, the bounds, and that it changes nothing
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each test migrates a database of its own, makes the rows and the disks
 * (scratch directories with a volume's marker) that it needs, and runs the
 * check as `axisd --check-database` does.  Titles are made up.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-storage.h"
#include "check/axis-database-check.h"
#include "db/axis-db-conn.h"
#include "db/axis-db-migrate.h"
#include "db/axis-db-pool.h"

typedef struct
{
	AxisTestDb *db;
	AxisDbPool *pool;
	gchar      *scratch;
	GPtrArray  *statements;	/* what the check sent, when observed */
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_db_pool_new(axis_test_db_get_url(fx->db), 2, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	fx->scratch = axis_test_storage_dir_new();
	fx->statements = g_ptr_array_new_with_free_func(g_free);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->db == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_db_pool_set_statement_observer(fx->pool, NULL, NULL);
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	axis_test_storage_dir_free(fx->scratch);
	g_ptr_array_unref(fx->statements);
	axis_test_log_reset();
}

#define SKIP_WITHOUT_DB(fx) do { if ((fx)->db == NULL) return; } while (0)

/* ── Helpers ────────────────────────────────────────────────────── */

static gint64
query_int(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->db, sql);

	g_assert_nonnull(text);
	return g_ascii_strtoll(text, NULL, 10);
}

static void
exec(
	Fixture     *fx,
	const gchar *sql
){
	axis_test_db_exec(fx->db, sql);
}

/* A formatted statement whose answer is one integer. */
static gint64 G_GNUC_PRINTF(2, 3)
queryf_int(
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

static void G_GNUC_PRINTF(2, 3)
execf(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	axis_test_db_exec(fx->db, sql);
}

/* mkdir -p of the path made of the NULL-ended components. */
static void
make_dir(
	const gchar *first,
	...
){
	g_autofree gchar *path = NULL;
	va_list args;

	va_start(args, first);
	path = g_build_filename_valist(first, &args);
	va_end(args);
	axis_test_storage_mkdir(path);
}

/* Writes @content to the path made of the NULL-ended components. */
static void
make_file(
	const gchar *content,
	const gchar *first,
	...
){
	g_autofree gchar *path = NULL;
	va_list args;

	va_start(args, first);
	path = g_build_filename_valist(first, &args);
	va_end(args);
	axis_test_storage_write(path, content);
}

/* A volume at a new directory @name of the scratch directory, carrying its
 * marker; its path in *@dir. */
static gint64
volume_with_marker(
	Fixture      *fx,
	const gchar  *name,
	gchar       **dir
){
	g_autofree gchar *uuid = g_uuid_string_random();
	gchar *path = g_build_filename(fx->scratch, name, NULL);
	gint64 id;

	axis_test_storage_mkdir(path);
	axis_test_storage_write_marker(path, uuid);
	id = queryf_int(fx, "INSERT INTO volume (uuid, name, path, mount_root, state,"
		" marker_created_at) VALUES ('%s', '%s', '%s', false, 'online', now()) RETURNING id", uuid, name, path);
	*dir = path;
	return id;
}

/* A volume row at @path, which the test makes as it likes (or not). */
static gint64
volume_at(
	Fixture     *fx,
	const gchar *name,
	const gchar *path
){
	g_autofree gchar *uuid = g_uuid_string_random();
	g_autofree gchar *sql = g_strdup_printf("INSERT INTO volume (uuid, name, path, mount_root, state,"
		" marker_created_at) VALUES ('%s', '%s', '%s', false, 'online', now()) RETURNING id", uuid, name, path);
	g_autofree gchar *text = axis_test_db_query(fx->db, sql);

	return g_ascii_strtoll(text, NULL, 10);
}

/* A library folder @rel of the volume, made on its disk. */
static gint64
root_on(
	Fixture     *fx,
	gint64       volume,
	const gchar *dir,
	const gchar *rel,
	const gchar *media
){
	g_autofree gchar *path = g_build_filename(dir, rel, NULL);
	g_autofree gchar *sql = g_strdup_printf("INSERT INTO library_root (volume_id, rel_path, media_type, name)"
		" VALUES (%" G_GINT64_FORMAT ", '%s', '%s', '%s') RETURNING id", volume, rel, media, rel);
	g_autofree gchar *text = NULL;

	axis_test_storage_mkdir(path);
	text = axis_test_db_query(fx->db, sql);
	return g_ascii_strtoll(text, NULL, 10);
}

static guint64
inode_of(const gchar *path)
{
	struct stat st;

	g_assert_cmpint(g_lstat(path, &st), ==, 0);
	return (guint64)st.st_ino;
}

static void
dump(const AxisDatabaseCheckReport *report)
{
	g_autofree gchar *text = axis_database_check_report_text(report);

	g_test_message("%s", text);
}

static AxisDatabaseCheckReport *
check_with(
	Fixture                        *fx,
	const AxisDatabaseCheckOptions *options
){
	AxisDatabaseCheckReport *report = axis_database_check_run(fx->pool, options);

	dump(report);
	return report;
}

static AxisDatabaseCheckReport *
check(Fixture *fx)
{
	return check_with(fx, NULL);
}

/* @report found exactly @n of @kind and listed them, each line of which
 * holds every one of the NULL-ended phrases in one of the lines. */
static void
assert_found(
	const AxisDatabaseCheckReport *report,
	AxisDatabaseCheckKind          kind,
	guint                          n,
	...
){
	const gchar *what;
	va_list args;

	g_assert_null(report->not_run);
	g_assert_cmpuint(report->found[kind], ==, n);
	g_assert_cmpuint(report->listed[kind]->len, ==, n);
	va_start(args, n);
	while ((what = va_arg(args, const gchar *)) != NULL) {
		gboolean seen = FALSE;
		guint i;

		for (i = 0; i < report->listed[kind]->len; i++)
			seen = seen || strstr(g_ptr_array_index(report->listed[kind], i), what) != NULL;
		if (!seen)
			g_error("'%s' is in no %s finding", what, axis_database_check_kind_name(kind));
	}
	va_end(args);
}

/* Nothing found of any kind but @except. */
static void
assert_only(
	const AxisDatabaseCheckReport *report,
	gint                           except
){
	guint i;

	for (i = 0; i < AXIS_DATABASE_CHECK_N_KINDS; i++) {
		if ((gint)i != except && report->found[i] != 0)
			g_error("found %" G_GUINT64_FORMAT " %s", report->found[i], axis_database_check_kind_name(i));
	}
}

static void
on_statement(
	const gchar        *sql,
	guint               n_params,
	const gchar *const *params,
	gpointer            data
){
	Fixture *fx = data;

	g_ptr_array_add(fx->statements, g_strdup(sql));
}

/* ── A clean database and disk ──────────────────────────────────── */

/* Spec: the check is read only, in the database and on the disks, and finds
 * nothing where the records and the disks agree. */
static void
test_clean(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *partial = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *sql = NULL;
	gint64 volume;
	gint64 root;
	gint64 import;
	gint64 file;
	guint i;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	root = root_on(fx, volume, dir, "films", "movies");
	g_assert_cmpint(root, >, 0);
	root_on(fx, volume, dir, "downloads", "downloads");
	make_dir(dir, "films", "Made-up Title (2001)", NULL);
	make_file("film", dir, "films", "Made-up Title (2001)", "Made-up Title (2001).mkv", NULL);
	/* A recycled file its record names, and an open import's temporary file. */
	make_dir(dir, ".axis-recycle", "films", "Made-up Title (2001)", NULL);
	kept = g_build_filename(dir, ".axis-recycle", "films", "Made-up Title (2001)", "old.mkv", NULL);
	axis_test_storage_write(kept, "old");
	sql = g_strdup_printf("INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size, how, state,"
		" remove_after) VALUES (%" G_GINT64_FORMAT ", 'films/Made-up Title (2001)/old.mkv', '.axis-recycle/films/"
		"Made-up Title (2001)/old.mkv', %" G_GUINT64_FORMAT ", 3, 'moved', 'kept', now() + interval '2 days')", volume,
		inode_of(kept));
	exec(fx, sql);
	import = queryf_int(fx, "INSERT INTO import (module, title_label, source_path, state,"
		" dest_volume_id) VALUES ('movies', 'Made-up Title (2001)', 'dl/Made-up', 'running', %" G_GINT64_FORMAT
		") RETURNING id", volume);
	file = queryf_int(fx, "INSERT INTO import_file (import_id, position, path, kind)"
		" VALUES (%" G_GINT64_FORMAT ", 0, 'Made-up.mkv', 'video') RETURNING id", import);
	g_free(sql);
	sql = g_strdup_printf("UPDATE import_file SET temp_name = '.axis-partial-' || id, step = 'temp' WHERE id = %"
		G_GINT64_FORMAT, file);
	exec(fx, sql);
	{
		g_autofree gchar *name = g_strdup_printf(".axis-partial-%" G_GINT64_FORMAT, file);

		partial = g_build_filename(dir, "films", "Made-up Title (2001)", name, NULL);
		axis_test_storage_write(partial, "part");
	}
	/* A partial name in a downloads folder is no library's. */
	make_file("x", dir, "downloads", ".axis-partial-5", NULL);
	/* A job whose lease ran out a moment ago is the sweeper's still. */
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, attempts, lease_token, lease_expires_at, started_at)"
		" VALUES ('" "import.run" "', 'downloads', 'running', 3, 1, gen_random_uuid(), now() - interval '1 minute',"
		" now() - interval '5 minutes')");

	before = axis_test_storage_digest(fx->scratch);
	axis_db_pool_set_statement_observer(fx->pool, on_statement, fx);
	report = check(fx);
	axis_db_pool_set_statement_observer(fx->pool, NULL, NULL);
	after = axis_test_storage_digest(fx->scratch);

	assert_only(report, -1);
	g_assert_cmpuint(report->not_looked_at->len, ==, 0);
	g_assert_cmpint(axis_database_check_report_status(report), ==, AXIS_DATABASE_CHECK_CLEAN);
	g_assert_cmpuint(report->volumes, ==, 1);
	g_assert_cmpuint(report->entries, >, 0);
	/* Nothing on the disk changed: not a name, a size, a mode, a time. */
	g_assert_cmpstr(before, ==, after);
	/* Nothing but reads, each in a read-only transaction of its own. */
	g_assert_cmpuint(fx->statements->len, >, 0);
	for (i = 0; i < fx->statements->len; i++) {
		const gchar *sent = g_ptr_array_index(fx->statements, i);

		if (!g_str_has_prefix(sent, "BEGIN") && !g_str_has_prefix(sent, "SET TRANSACTION READ ONLY") &&
		    !g_str_has_prefix(sent, "SET LOCAL ") && !g_str_has_prefix(sent, "SELECT ") &&
		    !g_str_has_prefix(sent, "WITH ") && !g_str_has_prefix(sent, "ROLLBACK"))
			g_error("the check sent: %s", sent);
	}
	text = axis_database_check_report_text(report);
	g_assert_nonnull(strstr(text, "nothing was changed in the database or on a disk"));
	g_assert_nonnull(strstr(text, "Orphaned jobs: none"));
	g_assert_nonnull(strstr(text, "Volumes without a marker: none"));
	g_assert_nonnull(strstr(text, "Exit status 0"));
}

/* ── Orphaned jobs ──────────────────────────────────────────────── */

/* Spec: a running job whose lease ran out long ago has no holder. */
static void
test_job_without_holder(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *text = NULL;

	SKIP_WITHOUT_DB(fx);
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, attempts, lease_token, lease_expires_at, started_at,"
		" worker_id) VALUES ('library.scan', 'scan', 'running', 3, 1, gen_random_uuid(), now() - interval '3 hours',"
		" now() - interval '4 hours', 'axisd:made-up-host:41:1')");
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, attempts, lease_token, lease_expires_at, started_at)"
		" VALUES ('import.run', 'downloads', 'running', 3, 1, gen_random_uuid(), now() - interval '30 seconds',"
		" now() - interval '1 minute')");
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_JOB_WITHOUT_HOLDER, 1, "(library.scan) is running",
		"its lease ran out 3 hours ago", "axisd:made-up-host:41:1", "no daemon holds it", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_JOB_WITHOUT_HOLDER);
	g_assert_cmpint(axis_database_check_report_status(report), ==, AXIS_DATABASE_CHECK_FINDINGS);
	text = axis_database_check_report_text(report);
	g_assert_nonnull(strstr(text, "Orphaned jobs: 1 finding\n  job-without-holder: job "));
	g_assert_nonnull(strstr(text, "Exit status 1: 1 finding of 1 kind."));
}

/* Spec: a queued or running job that names a record that is gone. */
static void
test_job_for_nothing(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	gint64 import;

	SKIP_WITHOUT_DB(fx);
	import = query_int(fx, "INSERT INTO import (module, title_label, source_path) VALUES ('movies',"
		" 'Made-up Title (2001)', 'dl/Made-up') RETURNING id");
	execf(fx, "INSERT INTO job (kind, queue, payload, max_attempts) VALUES"
		" ('import.run', 'downloads', '{\"import\": %" G_GINT64_FORMAT "}', 3) RETURNING id", import);
	exec(fx, "INSERT INTO job (kind, queue, payload, max_attempts) VALUES ('import.run', 'downloads',"
		" '{\"import\": 987654}', 3)");
	exec(fx, "INSERT INTO job (kind, queue, payload, max_attempts) VALUES ('youtube.fetch', 'youtube',"
		" '{\"video\": \"madeupvid01\"}', 1)");
	/* A finished job that names nothing is history, not an orphan. */
	exec(fx, "INSERT INTO job (kind, queue, state, payload, max_attempts, attempts, finished_at) VALUES"
		" ('import.run', 'downloads', 'succeeded', '{\"import\": 987655}', 3, 1, now())");
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_JOB_FOR_NOTHING, 2, "(import.run, queued) names the import \"987654\"",
		"(youtube.fetch, queued) names the YouTube video \"madeupvid01\"", "its handler refuses it", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_JOB_FOR_NOTHING);
}

/* ── Files that no row records ──────────────────────────────────── */

/* Spec: a file in the recycle folder that no kept record names, and one
 * whose record names its place with another inode. */
static void
test_recycle_file_unrecorded(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *sql = NULL;
	gint64 volume;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	make_dir(dir, ".axis-recycle", "films", "Made-up Title (2001)", NULL);
	make_file("stray", dir, ".axis-recycle", "films", "Made-up Title (2001)", "stray.mkv",
		NULL);
	make_file("swapped", dir, ".axis-recycle", "films", "Made-up Title (2001)", "swapped.mkv",
		NULL);
	sql = g_strdup_printf("INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size, how, state)"
		" VALUES (%" G_GINT64_FORMAT ", 'films/Made-up Title (2001)/swapped.mkv', '.axis-recycle/films/Made-up Title"
		" (2001)/swapped.mkv', 1, 7, 'moved', 'kept')", volume);
	exec(fx, sql);
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_RECYCLE_FILE_UNRECORDED, 2,
		".axis-recycle/films/Made-up Title (2001)/stray.mkv (5 bytes) is in the recycle folder",
		"so the recycle cleanup never removes it",
		"(the record of a file removed by hand names its place, and says it is kept with another inode)", NULL);
	/* The kept record's own file is not there either: another inode is. */
	assert_found(report, AXIS_DATABASE_CHECK_RECYCLE_ROW_WITHOUT_FILE, 1, "another file is there", NULL);
}

/* Spec: a temporary file in a library folder that no open import and no
 * conversion being placed records. */
static void
test_partial_file_unrecorded(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *name = NULL;
	gint64 volume;
	gint64 import;
	gint64 file;

	gint64 root;
	gint64 item;
	g_autofree gchar *item_name = NULL;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	root = root_on(fx, volume, dir, "films", "movies");
	folder = g_build_filename(dir, "films", "Made-up Title (2001)", NULL);
	axis_test_storage_mkdir(folder);
	make_file("seventy-seven", folder, ".axis-partial-77", NULL);
	/* The copy of a file that an import folder of Books is moving (or holds,
	 * its claimed file gone) is that import folder's own, by the item's id in
	 * its name. */
	item = queryf_int(fx, "INSERT INTO book_import_item (root_id, volume_id, path, kind, state, dest_root_id,"
		" dest_temp) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'a.epub', 'book', 'held', %"
		G_GINT64_FORMAT ", '.axis-partial-1') RETURNING id", root, volume, root);
	execf(fx, "UPDATE book_import_item SET dest_temp = '.axis-partial-' || (9000000000000000000 + id)"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id", item);
	item_name = g_strdup_printf(".axis-partial-%" G_GINT64_FORMAT, 9000000000000000000 + item);
	make_file("held copy", folder, item_name, NULL);
	/* One a finished import named: its run will not come back for it. */
	import = queryf_int(fx, "INSERT INTO import (module, title_label, source_path, state,"
		" finished_at, dest_volume_id) VALUES ('movies', 'Made-up Title (2001)', 'dl/Made-up', 'imported', now(), %"
		G_GINT64_FORMAT ") RETURNING id", volume);
	file = queryf_int(fx, "INSERT INTO import_file (import_id, position, path, kind)"
		" VALUES (%" G_GINT64_FORMAT ", 0, 'Made-up.mkv', 'video') RETURNING id", import);
	execf(fx, "UPDATE import_file SET temp_name = '.axis-partial-' || id, step ="
		" 'published' WHERE id = %" G_GINT64_FORMAT " RETURNING id", file);
	name = g_strdup_printf(".axis-partial-%" G_GINT64_FORMAT, file);
	make_file("left", folder, name, NULL);
	/* A name of Axis's folders is not walked as the library's. */
	make_dir(dir, "films", ".axis-work", NULL);
	make_file("x", dir, "films", ".axis-work", ".axis-partial-78", NULL);

	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED, 2, "library folder \"films\"",
		"Made-up Title (2001)/.axis-partial-77 (13 bytes) is a temporary file that no open import",
		"(imported) named it)", "so nothing removes it", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED);
}

/* ── Rows that point at nothing ─────────────────────────────────── */

/* Spec: a kept record of a retired file whose file is not there. */
static void
test_recycle_row_without_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *sql = NULL;
	gint64 volume;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	sql = g_strdup_printf("INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size, how, state,"
		" remove_after) VALUES (%" G_GINT64_FORMAT ", 'films/Made-up/gone.mkv', '.axis-recycle/films/Made-up/gone.mkv',"
		" 12, 7, 'moved', 'kept', '2031-01-02 03:04:00+00'), (%" G_GINT64_FORMAT ", 'films/Made-up/removed.mkv',"
		" '.axis-recycle/films/Made-up/removed.mkv', 13, 7, 'moved', 'removed', NULL)", volume, volume);
	exec(fx, sql);
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_RECYCLE_ROW_WITHOUT_FILE, 1,
		"says it keeps .axis-recycle/films/Made-up/gone.mkv in the recycle folder until 2031-01-02 03:04",
		"nothing is there: the retired file was removed outside Axis", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_RECYCLE_ROW_WITHOUT_FILE);
}

/* Spec: a folder of the index whose parent's row is gone. */
static void
test_folder_without_parent(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	gint64 volume;
	gint64 root;
	gint64 top;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	root = root_on(fx, volume, dir, "films", "movies");
	top = queryf_int(fx, "INSERT INTO library_dir (root_id, parent_id, path, name,"
		" direct_files, direct_bytes, total_files, total_bytes, subdirs) VALUES (%" G_GINT64_FORMAT ", NULL, '', '',"
		" 0, 0, 0, 0, 1) RETURNING id", root);
	execf(fx, "INSERT INTO library_dir (root_id, parent_id, path, name, direct_files,"
		" direct_bytes, total_files, total_bytes, subdirs) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ","
		" 'Made-up Title (2001)', 'Made-up Title (2001)', 1, 4, 1, 4, 0), (%" G_GINT64_FORMAT ", 987654,"
		" 'Lost/Other Made-up (1999)', 'Other Made-up (1999)', 1, 4, 1, 4, 0) RETURNING id", root, top, root);
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT, 1, "the folder \"Lost/Other Made-up (1999)\" of "
		"library folder \"films\"", "names as its parent the row 987654, which is gone", "until a complete scan of the library folder sets its "
		"parent again", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT);
}

/* Spec: a file unlinked by hand from a movie or a series that is gone. */
static void
test_unlink_without_title(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	gint64 volume;
	gint64 root;
	gint64 file;
	gint64 other;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	root = root_on(fx, volume, dir, "films", "movies");
	file = queryf_int(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind,"
		" size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads,"
		" first_seen_generation, last_seen_generation, changed_generation) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'Made-up Title (2001)/Made-up Title (2001).mkv', 'video', 4, 1, 0, 1, 0, 4401, 1, false,"
		" false, false, 1, 1, 1) RETURNING id", root, volume);
	other = queryf_int(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind,"
		" size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads,"
		" first_seen_generation, last_seen_generation, changed_generation) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'Made-up Series/Season 01/E01.mkv', 'video', 4, 1, 0, 1, 0, 4402, 1, false, false, false,"
		" 1, 1, 1) RETURNING id", root, volume);
	execf(fx, "INSERT INTO library_hand_unlink (file_id, module, owner_id) VALUES (%"
		G_GINT64_FORMAT ", 'movies', 987654), (%" G_GINT64_FORMAT ", 'tv', 987655) RETURNING file_id", file, other);
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_UNLINK_WITHOUT_TITLE, 2,
		"\"Made-up Title (2001)/Made-up Title (2001).mkv\" of library folder \"films\" was unlinked by hand from the "
		"movie 987654, which no longer exists", "from the series 987655", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_UNLINK_WITHOUT_TITLE);
}

/* ── Steps left unfinished (by-hand) ────────────────────────────── */

/* Spec (by-hand): a record of intent of a file renamed to match its link,
 * and a removed duplicate being put back, still there long after the step,
 * are findings; one made a moment ago is a step under way and is not.  A
 * file being put back is the row's, wherever it is: not a file that no row
 * records. */
static void
test_step_unfinished(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *recycled = NULL;
	gint64 volume;
	gint64 root;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	root = root_on(fx, volume, dir, "films", "movies");
	execf(fx, "INSERT INTO library_rename (root_id, dir_path, from_name, to_name, inode, by_user, created_at) VALUES"
		" (%" G_GINT64_FORMAT ", 'Made-up Title (2001)', 'made.up.title.mkv', 'Made-up Title (2001).mkv', 4501, 'root',"
		" now() - interval '1 day'), (%" G_GINT64_FORMAT ", 'Made-up Title (2001)', 'made.up.other.mkv',"
		" 'Made-up Other (2002).mkv', 4502, 'root', now()) RETURNING id", root, root);
	/* Being put back, its file still in the recycle folder: the row's. */
	recycled = g_build_filename(dir, ".axis-recycle", "films", "Made-up Title (2001)", "Made-up Title (2001).mkv", NULL);
	{
		g_autofree gchar *folder = g_path_get_dirname(recycled);

		axis_test_storage_mkdir(folder);
	}
	axis_test_storage_write(recycled, "made");
	execf(fx, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size, how, state, label,"
		" by_user, restored_by, restored_at) VALUES (%" G_GINT64_FORMAT ", 'films/Made-up Title (2001)/Made-up Title"
		" (2001).mkv', '.axis-recycle/films/Made-up Title (2001)/Made-up Title (2001).mkv', %" G_GUINT64_FORMAT ", 4,"
		" 'moved', 'restoring', 'Made-up Title (2001)', 'root', 'root', now() - interval '1 day') RETURNING id", volume,
		inode_of(recycled));
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_STEP_UNFINISHED, 2,
		"a file renamed to match its link (rename ", "made.up.title.mkv to Made-up Title (2001).mkv",
		"a removed duplicate put back (recycle row ", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_STEP_UNFINISHED);
}

/* ── Volumes without a marker ───────────────────────────────────── */

/* Spec: a directory with files and no marker, and a volume added without
 * one that still has none. */
static void
test_volume_without_marker(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *bare = g_build_filename(fx->scratch, "disk-bare", NULL);
	g_autofree gchar *late = g_build_filename(fx->scratch, "disk-late", NULL);
	g_autofree gchar *uuid = g_uuid_string_random();
	g_autofree gchar *sql = NULL;

	SKIP_WITHOUT_DB(fx);
	axis_test_storage_mkdir(bare);
	make_file("film", bare, "Made-up Title (2001).mkv", NULL);
	volume_at(fx, "Disk bare", bare);
	axis_test_storage_mkdir(late);
	sql = g_strdup_printf("INSERT INTO volume (uuid, name, path, mount_root, state, identity, ident_magic, ident_fsid,"
		" ident_ino, ident_bytes, marker_problem) VALUES ('%s', 'Disk late', '%s', false, 'read_only', 'filesystem',"
		" 61267, '00000000deadbeef', 2, 1000, 'the disk is mounted read-only')", uuid, late);
	exec(fx, sql);
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_VOLUME_WITHOUT_MARKER, 2, "volume \"Disk bare\": the directory",
		"has files and no marker (.axis-volume)", "volume \"Disk late\"", "was added without a marker",
		"(the last attempt to write it said: the disk is mounted read-only)", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_VOLUME_WITHOUT_MARKER);
}

/* Spec: a marker that is not valid, and another volume's. */
static void
test_volume_marker_not_its_own(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = g_build_filename(fx->scratch, "disk-two", NULL);
	g_autofree gchar *bad = g_build_filename(fx->scratch, "disk-bad", NULL);
	g_autofree gchar *uuid = NULL;

	SKIP_WITHOUT_DB(fx);
	volume_with_marker(fx, "disk-one", &one);
	uuid = axis_test_db_query(fx->db, "SELECT uuid FROM volume WHERE name = 'disk-one'");
	/* disk-one's marker, copied to where disk-two should be. */
	axis_test_storage_mkdir(two);
	axis_test_storage_write_marker(two, uuid);
	volume_at(fx, "disk-two", two);
	axis_test_storage_mkdir(bad);
	make_file("axis-volume 1\nuuid edited by hand\n", bad, ".axis-volume", NULL);
	volume_at(fx, "disk-bad", bad);
	report = check(fx);
	assert_found(report, AXIS_DATABASE_CHECK_VOLUME_MARKER_NOT_ITS_OWN, 2, "volume \"disk-two\": the directory",
		"carries the marker of volume \"disk-one\"", "volume \"disk-bad\": the marker", "is not a valid marker", NULL);
	assert_only(report, AXIS_DATABASE_CHECK_VOLUME_MARKER_NOT_ITS_OWN);
	g_assert_cmpuint(report->volumes, ==, 1);
}

/* ── What is not looked at, and the bounds ──────────────────────── */

/* Spec: a volume that is away is said not looked at, and the check cannot
 * say clean. */
static void
test_not_looked_at(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *gone = g_build_filename(fx->scratch, "disk-gone", NULL);
	g_autofree gchar *empty = g_build_filename(fx->scratch, "disk-empty", NULL);
	g_autofree gchar *text = NULL;

	SKIP_WITHOUT_DB(fx);
	volume_at(fx, "Disk gone", gone);
	axis_test_storage_mkdir(empty);
	volume_at(fx, "Disk empty", empty);
	report = check(fx);
	assert_only(report, -1);
	g_assert_cmpuint(report->not_looked_at->len, ==, 2);
	g_assert_cmpint(axis_database_check_report_status(report), ==, AXIS_DATABASE_CHECK_NOT_CHECKED);
	text = axis_database_check_report_text(report);
	g_assert_nonnull(strstr(text, "Volume \"Disk gone\": there is no directory at"));
	g_assert_nonnull(strstr(text, "Volume \"Disk empty\":"));
	g_assert_nonnull(strstr(text, "is an empty directory: no disk is mounted there"));
	g_assert_nonnull(strstr(text, "Exit status 2: nothing was found in what was looked at"));
}

/* Spec: each kind lists at most its bound, and counts the rest. */
static void
test_listing_bound(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *text = NULL;
	AxisDatabaseCheckOptions options;
	gint64 volume;
	gint64 root;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	root = root_on(fx, volume, dir, "films", "movies");
	execf(fx, "INSERT INTO library_dir (root_id, parent_id, path, name, direct_files,"
		" direct_bytes, total_files, total_bytes, subdirs) SELECT %" G_GINT64_FORMAT ", 900000 + n, 'Lost/Made-up '"
		" || n, 'Made-up ' || n, 0, 0, 0, 0, 0 FROM generate_series(1, 5) n RETURNING 1", root);
	memset(&options, 0, sizeof(options));
	options.max_listed = 3;
	report = check_with(fx, &options);
	g_assert_cmpuint(report->found[AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT], ==, 5);
	g_assert_cmpuint(report->listed[AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT]->len, ==, 3);
	text = axis_database_check_report_text(report);
	g_assert_nonnull(strstr(text, "Rows that point at nothing: 5 findings"));
	g_assert_nonnull(strstr(text, "folder-without-parent: and 2 more of this kind, not listed (the check lists 3 of "
		"each kind)."));
	g_assert_nonnull(strstr(text, "Exit status 1: 5 findings of 1 kind."));
}

/* Spec: a look stops at its bound of entries, and says so. */
static void
test_walk_bound(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *dir = NULL;
	AxisDatabaseCheckOptions options;
	gint64 volume;
	guint i;

	SKIP_WITHOUT_DB(fx);
	volume = volume_with_marker(fx, "disk-one", &dir);
	root_on(fx, volume, dir, "films", "movies");
	for (i = 0; i < 20; i++) {
		g_autofree gchar *name = g_strdup_printf("Made-up %u.mkv", i);

		make_file("x", dir, "films", name, NULL);
	}
	memset(&options, 0, sizeof(options));
	options.max_entries = 10;
	report = check_with(fx, &options);
	assert_only(report, -1);
	g_assert_cmpuint(report->not_looked_at->len, ==, 1);
	g_assert_nonnull(strstr(g_ptr_array_index(report->not_looked_at, 0), "the look stopped after 10 entries, its "
		"bound"));
	g_assert_cmpint(axis_database_check_report_status(report), ==, AXIS_DATABASE_CHECK_NOT_CHECKED);
}

/* Spec: a database at another schema version is not judged. */
static void
test_schema_version(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autofree gchar *text = NULL;

	SKIP_WITHOUT_DB(fx);
	exec(fx, "INSERT INTO axis_schema_migration (version, name, checksum) SELECT max(version) + 1, 'made_up_later',"
		" repeat('0', 64) FROM axis_schema_migration");
	report = check(fx);
	g_assert_nonnull(report->not_run);
	g_assert_nonnull(strstr(report->not_run, "the database's schema is not the one this build expects"));
	g_assert_cmpint(axis_database_check_report_status(report), ==, AXIS_DATABASE_CHECK_NOT_CHECKED);
	text = axis_database_check_report_text(report);
	g_assert_nonnull(strstr(text, "The check could not be made: "));
	g_assert_nonnull(strstr(text, "Exit status 2: the database could not be checked."));
}

/* Spec: beside a daemon, the check never waits long behind a lock: a table
 * another session holds is said not read, and the rest is checked. */
static void
test_beside_a_lock(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autoptr(AxisDbPool) holder = NULL;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;
	gint64 began;
	gdouble seconds;

	SKIP_WITHOUT_DB(fx);
	exec(fx, "WITH v AS (INSERT INTO volume (uuid, name, path, mount_root, state, marker_created_at) VALUES"
		" (gen_random_uuid(), 'disk-away', '/nonexistent/made-up', false, 'offline', now()) RETURNING id),"
		" r AS (INSERT INTO library_root (volume_id, rel_path, media_type, name) SELECT v.id, 'films', 'movies',"
		" 'films' FROM v RETURNING id)"
		" INSERT INTO library_dir (root_id, parent_id, path, name, direct_files, direct_bytes, total_files,"
		" total_bytes, subdirs) SELECT r.id, 987654, 'Lost', 'Lost', 0, 0, 0, 0, 0 FROM r");
	holder = axis_db_pool_new(axis_test_db_get_url(fx->db), 1, &error);
	g_assert_no_error(error);
	conn = axis_db_pool_acquire(holder, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "LOCK TABLE job IN ACCESS EXCLUSIVE MODE", 0, NULL, NULL, &error));
	g_assert_no_error(error);

	began = g_get_monotonic_time();
	report = check(fx);
	seconds = (g_get_monotonic_time() - began) / 1e6;
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(holder, conn);

	/* Two readings of the jobs, each given up after the lock timeout. */
	g_assert_cmpfloat(seconds, <, 20.0);
	g_assert_cmpuint(report->not_looked_at->len, >=, 2);
	g_assert_nonnull(strstr(g_ptr_array_index(report->not_looked_at, 0), "the running jobs could not be read"));
	g_assert_nonnull(strstr(g_ptr_array_index(report->not_looked_at, 1), "the queued and running jobs could not be "
		"read"));
	/* The rest was checked. */
	assert_found(report, AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT, 1, "row 987654", NULL);
}

#define ADD(path, func) \
	g_test_add(path, Fixture, NULL, fixture_setup, func, fixture_teardown)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD("/db/check/clean", test_clean);
	ADD("/db/check/job-without-holder", test_job_without_holder);
	ADD("/db/check/job-for-nothing", test_job_for_nothing);
	ADD("/db/check/recycle-file-unrecorded", test_recycle_file_unrecorded);
	ADD("/db/check/partial-file-unrecorded", test_partial_file_unrecorded);
	ADD("/db/check/recycle-row-without-file", test_recycle_row_without_file);
	ADD("/db/check/folder-without-parent", test_folder_without_parent);
	ADD("/db/check/unlink-without-title", test_unlink_without_title);
	ADD("/db/check/step-unfinished", test_step_unfinished);
	ADD("/db/check/volume-without-marker", test_volume_without_marker);
	ADD("/db/check/volume-marker-not-its-own", test_volume_marker_not_its_own);
	ADD("/db/check/not-looked-at", test_not_looked_at);
	ADD("/db/check/listing-bound", test_listing_bound);
	ADD("/db/check/walk-bound", test_walk_bound);
	ADD("/db/check/schema-version", test_schema_version);
	ADD("/db/check/beside-a-lock", test_beside_a_lock);

	return g_test_run();
}
