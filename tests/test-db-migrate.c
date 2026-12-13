/*
 * test-db-migrate.c - the migration runner against PostgreSQL
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "axis-test-db.h"
#include "db/axis-db-conn.h"
#include "db/axis-db-error.h"
#include "db/axis-db-migrate.h"
#include "db/axis-db-pool.h"
#include "db/axis-db-schema.h"

#ifndef AXIS_MIGRATION_DIR
#error "AXIS_MIGRATION_DIR must be defined by the build"
#endif

typedef struct
{
	AxisTestDb *db;
	AxisDbPool *pool;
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
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	axis_test_log_reset();
}

static gchar *
q(
	Fixture     *fx,
	const gchar *sql
){
	return axis_test_db_query(fx->db, sql);
}

static void
assert_query(
	Fixture     *fx,
	const gchar *sql,
	const gchar *expected
){
	g_autofree gchar *value = q(fx, sql);

	if (g_strcmp0(value, expected) != 0)
		g_error("%s: expected %s, got %s", sql,
			expected != NULL ? expected : "NULL", value != NULL ? value : "NULL");
}

/* What axis_schema_migration holds, one "version name checksum" per line. */
static gchar *
history(Fixture *fx)
{
	return q(fx, "SELECT coalesce(string_agg(version || ' ' || name || ' ' || checksum, E'\\n' "
		"ORDER BY version), '') FROM axis_schema_migration");
}

static void
assert_lock_free(Fixture *fx)
{
	assert_query(fx,
		"SELECT count(*) FROM pg_locks WHERE locktype = 'advisory' AND database = "
		"(SELECT oid FROM pg_database WHERE datname = current_database())", "0");
}

static void
assert_migration_error(
	GError      *error,
	const gchar *needle1,
	const gchar *needle2
){
	g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION);
	g_test_message("migration error: %s", error->message);
	if (strstr(error->message, needle1) == NULL)
		g_error("'%s' not in: %s", needle1, error->message);
	if (needle2 != NULL && strstr(error->message, needle2) == NULL)
		g_error("'%s' not in: %s", needle2, error->message);
}

#define M(v, n, s) { v, n, s, FALSE }
#define M_NOTX(v, n, s) { v, n, s, TRUE }
/* A timed migration: YYYYMMDDHHMMSS. */
#define T(v, n, s) { G_GINT64_CONSTANT(v), n, s, FALSE }

/* The record as a build from before timed names created it. */
#define OLD_TABLE_SQL \
	"CREATE TABLE axis_schema_migration (version integer PRIMARY KEY CHECK (version > 0)," \
	" name text NOT NULL, checksum text NOT NULL, applied_at timestamptz NOT NULL DEFAULT now())"

#define VERSION_TYPE_SQL \
	"SELECT format_type(atttypid, atttypmod) FROM pg_attribute" \
	" WHERE attrelid = 'axis_schema_migration'::regclass AND attname = 'version'"

/* The migrations of data/migrations whose version is at most @last, in
 * order, read from the files; their strings are kept in @keep. */
static GArray *
read_migrations(
	gint64     last,
	GPtrArray *keep
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	GArray *list = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	const gchar *entry;
	guint i;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (version > last)
			break;
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(list, migration);
	}
	return list;
}

/* Spec: Empty database is brought up to date (with the migrations
 * compiled into the binary) */
static void
test_builtin_from_empty(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GString) expected = g_string_new(NULL);
	g_autofree gchar *recorded = NULL;
	const gchar *entry;
	guint i;

	if (fx->db == NULL)
		return;

	assert_query(fx, "SELECT to_regclass('axis_schema_migration') IS NULL", "t");
	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);

	/* Every file in data/migrations, in order, with the SHA-256 of its
	 * bytes as they are on disk. */
	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	g_assert_cmpuint(files->len, >=, 1);

	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		g_autofree gchar *contents = NULL;
		g_autofree gchar *name = NULL;
		g_autofree gchar *checksum = NULL;
		gsize length = 0;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		/* The numbered ones first, without a gap, as they were made. */
		if (version <= AXIS_DB_MIGRATION_MAX_NUMBERED)
			g_assert_cmpint(version, ==, i + 1);
		g_assert_true(g_file_get_contents(path, &contents, &length, &error));
		checksum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)contents, length);
		g_string_append_printf(expected, "%s%" G_GINT64_FORMAT " %s %s", i > 0 ? "\n" : "", version, name,
			checksum);
	}

	recorded = history(fx);
	g_assert_cmpstr(recorded, ==, expected->str);
	/* A table made now takes a timed version from the start. */
	assert_query(fx, VERSION_TYPE_SQL, "bigint");
	assert_query(fx, "SELECT count(*) FROM axis_schema_migration WHERE name = 'migration_names_by_time'", "1");

	/* 0001_schema_baseline: the setting table, exactly. */
	assert_query(fx,
		"SELECT string_agg(column_name || ' ' || data_type || ' ' || is_nullable || ' ' || "
		"coalesce(column_default, '-'), ', ' ORDER BY ordinal_position) "
		"FROM information_schema.columns WHERE table_name = 'setting'",
		"key text NO -, value jsonb NO -, updated_at timestamp with time zone NO now()");
	assert_query(fx,
		"SELECT string_agg(a.attname, ',') FROM pg_index i JOIN pg_attribute a "
		"ON a.attrelid = i.indrelid AND a.attnum = ANY(i.indkey) "
		"WHERE i.indrelid = 'setting'::regclass AND i.indisprimary", "key");
	axis_test_db_exec(fx->db, "INSERT INTO setting (key, value) VALUES ('k', '{\"a\": 1}')");
	assert_query(fx, "SELECT value->>'a' FROM setting WHERE key = 'k'", "1");

	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/* Spec: Running again changes nothing */
static void
test_builtin_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint applied;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate(fx->pool, &error));
	applied = axis_test_log_count(G_LOG_LEVEL_INFO, "applied migration *");
	g_assert_cmpuint(applied, >=, 1);
	before = q(fx, "SELECT string_agg(version || applied_at::text, ',' ORDER BY version) "
		"FROM axis_schema_migration");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);

	after = q(fx, "SELECT string_agg(version || applied_at::text, ',' ORDER BY version) "
		"FROM axis_schema_migration");
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "applied migration *"), ==, applied);
	assert_lock_free(fx);
}

static const AxisDbMigration good[] = {
	M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
	M(2, "make_b", "CREATE TABLE b (x integer);\n"),
	M(3, "make_c", "CREATE TABLE c (x integer);\n")
};

/* Spec: Failing migration leaves no trace */
static void
test_failing_migration(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration list[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "half_done", "CREATE TABLE b (x integer);\nINSERT INTO b VALUES (1);\n"
			"UPDATE a SET x = 2;\nSELECT 1 / 0;\nCREATE TABLE never (x integer);\n"),
		M(3, "make_c", "CREATE TABLE c (x integer);\n")
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *recorded = NULL;

	if (fx->db == NULL)
		return;

	g_assert_false(axis_db_migrate_with(fx->pool, list, G_N_ELEMENTS(list), &error));
	assert_migration_error(error, "0002_half_done", "division by zero");
	g_clear_error(&error);

	/* None of 0002's statements took effect; 0001 stays; 0003 never ran. */
	assert_query(fx, "SELECT to_regclass('b') IS NULL", "t");
	assert_query(fx, "SELECT to_regclass('never') IS NULL", "t");
	assert_query(fx, "SELECT to_regclass('c') IS NULL", "t");
	assert_query(fx, "SELECT string_agg(x::text, ',') FROM a", "1");
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration", "1");
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);

	/* Fixed, it goes through, and only the missing ones are applied. */
	g_assert_true(axis_db_migrate_with(fx->pool, good, G_N_ELEMENTS(good), &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration", "1,2,3");
	assert_query(fx, "SELECT count(*) FROM a", "1");
}

typedef struct
{
	AxisTestDb *db;
	GMutex     *lock;
	GCond      *cond;
	gboolean   *go;
	gboolean    ok;
	gchar      *message;
} Runner;

static gpointer
runner_thread(gpointer data)
{
	static const AxisDbMigration slow[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nSELECT pg_sleep(0.3);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\nINSERT INTO b VALUES (1);\n"),
		M(3, "make_c", "CREATE TABLE c (x integer);\n")
	};
	Runner *r = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbPool) pool = NULL;

	/* Each runner its own pool, as two daemons would have. */
	pool = axis_db_pool_new(axis_test_db_get_url(r->db), 1, &error);
	g_assert_no_error(error);

	g_mutex_lock(r->lock);
	while (!*r->go)
		g_cond_wait(r->cond, r->lock);
	g_mutex_unlock(r->lock);

	r->ok = axis_db_migrate_with(pool, slow, G_N_ELEMENTS(slow), &error);
	if (error != NULL)
		r->message = g_strdup(error->message);

	return NULL;
}

/* Spec: Two runners at once */
static void
test_concurrent_runners(Fixture *fx, gconstpointer data)
{
	GMutex lock;
	GCond cond;
	gboolean go = FALSE;
	Runner runners[2];
	GThread *threads[2];
	guint i;

	if (fx->db == NULL)
		return;

	g_mutex_init(&lock);
	g_cond_init(&cond);
	for (i = 0; i < 2; i++) {
		memset(&runners[i], 0, sizeof(runners[i]));
		runners[i].db = fx->db;
		runners[i].lock = &lock;
		runners[i].cond = &cond;
		runners[i].go = &go;
		threads[i] = g_thread_new("runner", runner_thread, &runners[i]);
	}

	/* Both pools are connected before either is let go. */
	g_usleep(200 * 1000);
	g_mutex_lock(&lock);
	go = TRUE;
	g_cond_broadcast(&cond);
	g_mutex_unlock(&lock);

	for (i = 0; i < 2; i++) {
		g_thread_join(threads[i]);
		if (!runners[i].ok)
			g_error("runner %u failed: %s", i, runners[i].message);
		g_free(runners[i].message);
	}

	assert_query(fx, "SELECT string_agg(version || ':' || n, ',' ORDER BY version) FROM "
		"(SELECT version, count(*) AS n FROM axis_schema_migration GROUP BY version) s",
		"1:1,2:1,3:1");
	assert_query(fx, "SELECT count(*) FROM b", "1");
	assert_lock_free(fx);
	g_test_message("runners that waited for the lock: %u",
		axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*waiting for it to finish*"));

	g_mutex_clear(&lock);
	g_cond_clear(&cond);
}

/* A runner started while the lock is held waits, says so, and then finds
 * the work it would have done. */
static void
test_waits_for_lock(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *locked = NULL;
	g_autofree gchar *sql = NULL;
	GMutex lock;
	GCond cond;
	gboolean go = TRUE;
	Runner runner;
	GThread *thread;

	if (fx->db == NULL)
		return;

	sql = g_strdup_printf("SELECT pg_advisory_lock(%" G_GINT64_FORMAT ")", AXIS_DB_MIGRATION_LOCK_KEY);
	locked = q(fx, sql);

	g_mutex_init(&lock);
	g_cond_init(&cond);
	memset(&runner, 0, sizeof(runner));
	runner.db = fx->db;
	runner.lock = &lock;
	runner.cond = &cond;
	runner.go = &go;
	thread = g_thread_new("runner", runner_thread, &runner);

	/* Bounded wait for the "waiting" message, then let it go. */
	{
		gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

		while (axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*waiting for it to finish*") == 0) {
			g_assert_cmpint(g_get_monotonic_time(), <, deadline);
			g_usleep(10 * 1000);
		}
	}
	assert_query(fx, "SELECT to_regclass('axis_schema_migration') IS NULL", "t");

	g_free(sql);
	sql = g_strdup_printf("SELECT pg_advisory_unlock(%" G_GINT64_FORMAT ")", AXIS_DB_MIGRATION_LOCK_KEY);
	g_free(locked);
	locked = q(fx, sql);
	g_assert_cmpstr(locked, ==, "t");

	g_thread_join(thread);
	if (!runner.ok)
		g_error("runner failed: %s", runner.message);
	assert_query(fx, "SELECT count(*) FROM axis_schema_migration", "3");

	g_mutex_clear(&lock);
	g_cond_clear(&cond);
}

/* Spec: Applied migration was edited */
static void
test_edited_checksum(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration edited[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1); \n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n")
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate_with(fx->pool, good, 1, &error));
	g_assert_no_error(error);
	before = history(fx);

	/* One added space is an edit. */
	g_assert_false(axis_db_migrate_with(fx->pool, edited, G_N_ELEMENTS(edited), &error));
	assert_migration_error(error, "0001_make_a", "changed since it was applied");

	after = history(fx);
	g_assert_cmpstr(after, ==, before);
	assert_query(fx, "SELECT to_regclass('b') IS NULL", "t");
	assert_lock_free(fx);
}

/* A renamed migration is refused the same way. */
static void
test_renamed(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration renamed[] = {
		M(1, "make_alpha", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n")
	};
	g_autoptr(GError) error = NULL;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate_with(fx->pool, good, 1, &error));
	g_assert_false(axis_db_migrate_with(fx->pool, renamed, 1, &error));
	assert_migration_error(error, "make_a", "make_alpha");
}

/* Spec: Database is newer than the binary */
static void
test_newer_database(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate_with(fx->pool, good, 1, &error));
	axis_test_db_exec(fx->db,
		"INSERT INTO axis_schema_migration (version, name, checksum) "
		"VALUES (5, 'from_the_future', 'f00d')");

	g_assert_false(axis_db_migrate_with(fx->pool, good, G_N_ELEMENTS(good), &error));
	assert_migration_error(error, "newer version", "0005_from_the_future");

	/* Nothing applied: 0002 was pending and stays so. */
	assert_query(fx, "SELECT to_regclass('b') IS NULL", "t");
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration", "1,5");
	assert_lock_free(fx);
	g_clear_error(&error);

	/* A timed one this build does not have, named as its file. */
	axis_test_db_exec(fx->db, "DELETE FROM axis_schema_migration WHERE version = 5");
	axis_test_db_exec(fx->db,
		"INSERT INTO axis_schema_migration (version, name, checksum) "
		"VALUES (20261205090000, 'made_up_later', 'f00d')");
	g_assert_false(axis_db_migrate_with(fx->pool, good, G_N_ELEMENTS(good), &error));
	assert_migration_error(error, "the database records migration 20261205090000_made_up_later, which this build "
		"of Axis does not have", "newer version");
	assert_query(fx, "SELECT to_regclass('b') IS NULL", "t");
	assert_lock_free(fx);
}

/*
 * Spec: A migration that sorts before an applied one.  A timed migration
 * that is not applied and sorts before one that is (a branch merged after
 * another with a later time, against rule (b)), and a numbered one that is
 * missing before an applied one: refused, both named, nothing applied.
 */
static void
test_out_of_order(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration applied[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n"),
		T(20261205090000, "made_up_later", "CREATE TABLE later (x integer);\n")
	};
	static const AxisDbMigration merged_after[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n"),
		T(20261204120000, "made_up_early", "CREATE TABLE early (x integer);\n"),
		T(20261205090000, "made_up_later", "CREATE TABLE later (x integer);\n"),
		T(20261206090000, "made_up_last", "CREATE TABLE last (x integer);\n")
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *checksum = axis_db_migration_checksum(good[2].sql);
	g_autofree gchar *sql = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate_with(fx->pool, applied, G_N_ELEMENTS(applied), &error));
	g_assert_no_error(error);
	before = history(fx);

	g_assert_false(axis_db_migrate_with(fx->pool, merged_after, G_N_ELEMENTS(merged_after), &error));
	assert_migration_error(error, "migration 20261204120000_made_up_early is not applied, but "
		"20261205090000_made_up_later, which sorts after it, is", "make new-migration");
	g_clear_error(&error);
	/* Nothing applied, not even the one that would come last. */
	assert_query(fx, "SELECT to_regclass('early') IS NULL AND to_regclass('last') IS NULL", "t");
	after = history(fx);
	g_assert_cmpstr(after, ==, before);
	assert_lock_free(fx);

	/* A numbered one missing before an applied one, as a gap was. */
	axis_test_db_exec(fx->db, "DROP TABLE a, b, later; DELETE FROM axis_schema_migration");
	g_assert_true(axis_db_migrate_with(fx->pool, good, 1, &error));
	sql = g_strdup_printf("INSERT INTO axis_schema_migration (version, name, checksum) "
		"VALUES (3, 'make_c', '%s')", checksum);
	axis_test_db_exec(fx->db, sql);

	g_assert_false(axis_db_migrate_with(fx->pool, good, G_N_ELEMENTS(good), &error));
	assert_migration_error(error, "migration 0002_make_b is not applied, but 0003_make_c", NULL);
	assert_query(fx, "SELECT to_regclass('b') IS NULL", "t");
}

/*
 * Spec: A migration renamed after it was applied.  A migration reached main
 * out of order, and an installation applied it under its name, before the
 * one it should have followed.  The build that mends it keeps its bytes and
 * gives it a later time.  That build refuses the installation, says that it
 * has the migration under another name, and gives the statement that moves
 * the record; after it, the build starts.  With other bytes, with a
 * migration of the build before it that is not applied, or with another
 * applied migration edited, it is the plain refusal.
 */
static void
test_renamed_after_applied(Fixture *fx, gconstpointer data)
{
#define EARLY_SQL "CREATE TABLE early (x integer);\n"
#define LATER_SQL "CREATE TABLE later (x integer);\n"
	static const AxisDbMigration out_of_order[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n"),
		T(20261202000000, "made_up_early", EARLY_SQL),
		T(20261203000000, "made_up_later", LATER_SQL)
	};
	static const AxisDbMigration mended[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n"),
		T(20261203000000, "made_up_later", LATER_SQL),
		T(20261204000000, "made_up_early", EARLY_SQL),
		T(20261205000000, "made_up_last", "CREATE TABLE last (x integer);\n")
	};
	static const AxisDbMigration other_bytes[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n"),
		T(20261203000000, "made_up_later", LATER_SQL),
		T(20261204000000, "made_up_early", "-- renamed\n" EARLY_SQL)
	};
	static const AxisDbMigration one_between[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n"),
		T(20261203000000, "made_up_later", LATER_SQL),
		T(20261203120000, "made_up_between", "CREATE TABLE between_them (x integer);\n"),
		T(20261204000000, "made_up_early", EARLY_SQL)
	};
	static const AxisDbMigration edited_too[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (y integer);\n"),
		T(20261203000000, "made_up_later", LATER_SQL),
		T(20261204000000, "made_up_early", EARLY_SQL)
	};
#undef EARLY_SQL
#undef LATER_SQL
	static const gchar move[] = "BEGIN; UPDATE axis_schema_migration SET version = 20261204000000, "
		"name = 'made_up_early' WHERE version = 20261202000000; COMMIT;";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	if (fx->db == NULL)
		return;

	/* Applied in name order, the early one first. */
	g_assert_true(axis_db_migrate_with(fx->pool, out_of_order, G_N_ELEMENTS(out_of_order), &error));
	g_assert_no_error(error);
	before = history(fx);

	/* Other bytes: the plain refusal. */
	g_assert_false(axis_db_migrate_with(fx->pool, other_bytes, G_N_ELEMENTS(other_bytes), &error));
	assert_migration_error(error, "the database records migration 20261202000000_made_up_early, which this build "
		"of Axis does not have", "newer version");
	g_assert_null(strstr(error->message, "UPDATE"));
	g_clear_error(&error);

	/* A migration of the build between the two, which the database does not
	 * record: moving the record would not be enough, and nothing says to. */
	g_assert_false(axis_db_migrate_with(fx->pool, one_between, G_N_ELEMENTS(one_between), &error));
	assert_migration_error(error, "which this build of Axis does not have", "newer version");
	g_assert_null(strstr(error->message, "UPDATE"));
	g_clear_error(&error);

	/* An applied migration of the build edited besides: the move would not
	 * be enough either. */
	g_assert_false(axis_db_migrate_with(fx->pool, edited_too, G_N_ELEMENTS(edited_too), &error));
	assert_migration_error(error, "which this build of Axis does not have", "newer version");
	g_assert_null(strstr(error->message, "UPDATE"));
	g_clear_error(&error);

	/* The mending build: refused, with the statement. */
	g_assert_false(axis_db_migrate_with(fx->pool, mended, G_N_ELEMENTS(mended), &error));
	assert_migration_error(error, "the database records migration 20261202000000_made_up_early, which this build "
		"of Axis has, with the same contents, as 20261204000000_made_up_early", move);
	g_assert_nonnull(strstr(error->message, "Nothing was applied"));
	g_clear_error(&error);
	assert_query(fx, "SELECT to_regclass('last') IS NULL AND to_regclass('between_them') IS NULL", "t");
	after = history(fx);
	g_assert_cmpstr(after, ==, before);
	assert_lock_free(fx);

	/* The statement, as given, and the build goes on. */
	axis_test_db_exec(fx->db, move);
	g_assert_true(axis_db_migrate_with(fx->pool, mended, G_N_ELEMENTS(mended), &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT string_agg(version || ' ' || name, ',' ORDER BY version) FROM axis_schema_migration",
		"1 make_a,2 make_b,20261203000000 made_up_later,20261204000000 made_up_early,"
		"20261205000000 made_up_last");
	assert_query(fx, "SELECT to_regclass('last') IS NOT NULL", "t");
	assert_lock_free(fx);
}

/*
 * Spec: Timed migrations after the numbered ones, The log at start.  Two in
 * one run, then one more in a later run, then nothing.
 */
static void
test_timed_after_numbered(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration list[] = {
		M(1, "make_a", "CREATE TABLE a (x integer);\nINSERT INTO a VALUES (1);\n"),
		M(2, "make_b", "CREATE TABLE b (x integer);\n"),
		/* The second reads what the first made: they run in this order. */
		T(20261204120000, "made_up_early", "ALTER TABLE a ADD COLUMN y integer;\n"),
		T(20261205090000, "made_up_later", "UPDATE a SET y = x + 1;\n"),
		T(20261206090000, "made_up_last", "UPDATE a SET y = y * 10;\n")
	};
	g_autoptr(GError) error = NULL;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate_with(fx->pool, list, 2, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO,
		"database schema migrated from version 0000 to 0002 (2 applied)"), ==, 1);

	g_assert_true(axis_db_migrate_with(fx->pool, list, 4, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration",
		"1,2,20261204120000,20261205090000");
	assert_query(fx, "SELECT y FROM a", "2");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO,
		"database schema migrated from version 0002 to 20261205090000 (2 applied)"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO,
		"applied migration 20261204120000_made_up_early in * ms"), ==, 1);

	g_assert_true(axis_db_migrate_with(fx->pool, list, G_N_ELEMENTS(list), &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT y FROM a", "20");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO,
		"database schema migrated from version 20261205090000 to 20261206090000 (1 applied)"), ==, 1);

	g_assert_true(axis_db_migrate_with(fx->pool, list, G_N_ELEMENTS(list), &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT y FROM a", "20");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO,
		"database schema is up to date at version 20261206090000"), ==, 1);
	assert_lock_free(fx);
}

/*
 * Spec: A database at 0101.  The record as a build from before timed names
 * wrote it (an integer version), with every numbered migration applied;
 * then this build's own list: every row as it was, the first timed migration
 * applied and recorded, a bigint version, and the schema the manifest says
 * (a new installation's).
 */
static void
test_carry_over(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) numbered = NULL;
	g_autoptr(AxisDbSchemaReport) report = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *newest = NULL;
	g_autofree gchar *count = NULL;

	if (fx->db == NULL)
		return;

	axis_test_db_exec(fx->db, OLD_TABLE_SQL);
	numbered = read_migrations(AXIS_DB_MIGRATION_MAX_NUMBERED, keep);
	g_assert_cmpuint(numbered->len, >=, 101);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)numbered->data, numbered->len, &error));
	g_assert_no_error(error);
	assert_query(fx, VERSION_TYPE_SQL, "integer");
	before = q(fx, "SELECT string_agg(version || ' ' || name || ' ' || checksum || ' ' || applied_at, E'\\n'"
		" ORDER BY version) FROM axis_schema_migration");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	assert_query(fx, VERSION_TYPE_SQL, "bigint");
	after = q(fx, "SELECT string_agg(version || ' ' || name || ' ' || checksum || ' ' || applied_at, E'\\n'"
		" ORDER BY version) FROM axis_schema_migration WHERE version <= 999");
	g_assert_cmpstr(after, ==, before);
	assert_query(fx, "SELECT version || ' ' || name FROM axis_schema_migration WHERE version > 999 ORDER BY version"
		" LIMIT 1", "20261203162159 migration_names_by_time");
	newest = axis_db_migration_format_version(axis_db_migrate_latest_version());
	count = q(fx, "SELECT count(*) FROM axis_schema_migration");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "applied migration 20261203162159_migration_names_by_time"
		" in * ms"), ==, 1);
	g_assert_true(axis_db_migrate_check_current(fx->pool, 2000, &error));
	g_assert_no_error(error);
	g_test_message("carried over: %s rows, newest %s", count, newest);

	/* The schema check finds what a new installation has. */
	report = axis_db_schema_check(fx->pool, NULL, AXIS_DB_SCHEMA_STRICT);
	g_assert_null(report->not_run);
	g_assert_cmpuint(report->differences->len, ==, 0);
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

typedef struct
{
	AxisTestDb            *db;
	const AxisDbMigration *list;
	guint                  n;
	gboolean               ok;
	gchar                 *message;
} Carrier;

static gpointer
carrier_thread(gpointer data)
{
	Carrier *c = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbPool) pool = NULL;

	pool = axis_db_pool_new(axis_test_db_get_url(c->db), 1, &error);
	g_assert_no_error(error);
	c->ok = axis_db_migrate_with(pool, c->list, c->n, &error);
	if (error != NULL)
		c->message = g_strdup(error->message);
	return NULL;
}

/*
 * Spec: The carry-over is interrupted.  The widening waits for a lock that
 * another session holds on the record, and its connection is ended there:
 * the record, its rows and its type are as they were, nothing is recorded,
 * and no lock is left.  Then it fails after the widening ran, before its row
 * is written: the same.  The next run carries it over, and records a timed
 * migration after it in the same run.
 */
static void
test_carry_over_interrupted(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration after_widening = T(20261204000000, "made_up_after",
		"CREATE TABLE after_widening (x integer);\n");
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) all = NULL;
	g_autoptr(GArray) list = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	g_autoptr(AxisDbPool) holder = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisDbConn *conn;
	const AxisDbMigration *widening = NULL;
	Carrier carrier;
	GThread *thread;
	guint i;

	if (fx->db == NULL)
		return;

	/* Two numbered migrations of the old record, then the real first timed
	 * one, as it is in data/migrations. */
	all = read_migrations(G_MAXINT64, keep);
	for (i = 0; i < all->len; i++) {
		if (g_strcmp0(g_array_index(all, AxisDbMigration, i).name, "migration_names_by_time") == 0)
			widening = &g_array_index(all, AxisDbMigration, i);
	}
	g_assert_nonnull(widening);
	g_array_append_vals(list, good, 2);
	g_array_append_vals(list, widening, 1);
	/* And one more timed migration, recorded in the same run as the
	 * widening, on the session that widened. */
	g_array_append_vals(list, &after_widening, 1);

	axis_test_db_exec(fx->db, OLD_TABLE_SQL);
	g_assert_true(axis_db_migrate_with(fx->pool, good, 2, &error));
	g_assert_no_error(error);
	before = history(fx);

	holder = axis_db_pool_new(axis_test_db_get_url(fx->db), 1, &error);
	g_assert_no_error(error);
	conn = axis_db_pool_acquire(holder, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "LOCK TABLE axis_schema_migration IN ACCESS SHARE MODE", 0, NULL, NULL,
		&error));
	g_assert_no_error(error);

	memset(&carrier, 0, sizeof(carrier));
	carrier.db = fx->db;
	carrier.list = (const AxisDbMigration *)list->data;
	carrier.n = list->len;
	thread = g_thread_new("carrier", carrier_thread, &carrier);

	/* The widening waits for the lock (the only session that asks for an
	 * ACCESS EXCLUSIVE lock on the record): end its connection there.  A
	 * bounded wait for it to be seen waiting, however slow the machine.  The
	 * lost connection is the run's error, not a log line.  The one line
	 * allowed: the server lets go of the ended session's migration lock a
	 * moment after its client has the error, so the next run may wait for it
	 * and say so. */
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "another process is migrating the database; waiting for it to finish");
	{
		gint64 deadline = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;

		for (;;) {
			g_autofree gchar *ended = q(fx, "SELECT count(pg_terminate_backend(pid)) FROM pg_locks"
				" WHERE locktype = 'relation' AND database = (SELECT oid FROM pg_database"
				" WHERE datname = current_database()) AND relation = 'axis_schema_migration'::regclass"
				" AND mode = 'AccessExclusiveLock' AND NOT granted");

			if (g_strcmp0(ended, "1") == 0)
				break;
			g_assert_cmpint(g_get_monotonic_time(), <, deadline);
			g_usleep(20 * 1000);
		}
	}
	g_thread_join(thread);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(holder, conn);

	g_assert_false(carrier.ok);
	g_test_message("the interrupted run: %s", carrier.message);
	g_assert_nonnull(strstr(carrier.message, "migration 20261203162159_migration_names_by_time failed"));
	g_free(carrier.message);
	assert_query(fx, VERSION_TYPE_SQL, "integer");
	after = history(fx);
	g_assert_cmpstr(after, ==, before);
	assert_lock_free(fx);

	/* Ended after the widening ran and before its row is written (a trigger
	 * refuses the row): the widening goes with it, in one transaction. */
	axis_test_db_exec(fx->db, "CREATE FUNCTION refuse_row() RETURNS trigger LANGUAGE plpgsql AS"
		" $$BEGIN RAISE EXCEPTION 'made-up refusal of the row'; END$$");
	axis_test_db_exec(fx->db, "CREATE TRIGGER refuse_row BEFORE INSERT ON axis_schema_migration"
		" FOR EACH ROW EXECUTE FUNCTION refuse_row()");
	g_assert_false(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)list->data, list->len, &error));
	assert_migration_error(error, "migration 20261203162159_migration_names_by_time failed",
		"made-up refusal of the row");
	g_clear_error(&error);
	assert_query(fx, VERSION_TYPE_SQL, "integer");
	g_free(after);
	after = history(fx);
	g_assert_cmpstr(after, ==, before);
	axis_test_db_exec(fx->db, "DROP TRIGGER refuse_row ON axis_schema_migration; DROP FUNCTION refuse_row()");
	assert_lock_free(fx);

	/* The next run carries it over. */
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)list->data, list->len, &error));
	g_assert_no_error(error);
	assert_query(fx, VERSION_TYPE_SQL, "bigint");
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration",
		"1,2,20261203162159,20261204000000");
	assert_query(fx, "SELECT to_regclass('after_widening') IS NOT NULL", "t");
	assert_lock_free(fx);
}

/* The marker runs a migration outside a transaction (CREATE INDEX
 * CONCURRENTLY refuses to run inside one), and records it afterwards. */
static void
test_no_transaction_marker(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration with_marker[] = {
		M(1, "make_t", "CREATE TABLE t (x integer, y integer);\n"),
		M_NOTX(2, "index_x", "-- axis:no-transaction\n-- SPDX-License-Identifier: AGPL-3.0-or-later\n"
			"CREATE INDEX CONCURRENTLY t_x ON t (x);\n")
	};
	static const AxisDbMigration without_marker[] = {
		M(1, "make_t", "CREATE TABLE t (x integer, y integer);\n"),
		M_NOTX(2, "index_x", "-- axis:no-transaction\n-- SPDX-License-Identifier: AGPL-3.0-or-later\n"
			"CREATE INDEX CONCURRENTLY t_x ON t (x);\n"),
		M(3, "index_y", "CREATE INDEX CONCURRENTLY t_y ON t (y);\n")
	};
	g_autoptr(GError) error = NULL;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate_with(fx->pool, with_marker, G_N_ELEMENTS(with_marker), &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT indisvalid FROM pg_index WHERE indexrelid = 't_x'::regclass", "t");
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration", "1,2");

	/* Without the marker the same statement runs in a transaction, which
	 * the server refuses. */
	g_assert_false(axis_db_migrate_with(fx->pool, without_marker, G_N_ELEMENTS(without_marker), &error));
	assert_migration_error(error, "0003_index_y", "transaction block");
	assert_query(fx, "SELECT to_regclass('t_y') IS NULL", "t");
	assert_lock_free(fx);
}

static void
test_no_transaction_failures(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration failing[] = {
		M(1, "make_t", "CREATE TABLE t (x integer);\n"),
		M_NOTX(2, "index_bad", "-- axis:no-transaction\nCREATE INDEX CONCURRENTLY t_bad ON t (nope);\n")
	};
	/* More than one statement is refused whole: neither table appears. */
	static const AxisDbMigration two_statements[] = {
		M(1, "make_t", "CREATE TABLE t (x integer);\n"),
		M_NOTX(2, "two", "-- axis:no-transaction\nCREATE TABLE u (x integer);\nCREATE TABLE v (x integer);\n")
	};
	g_autoptr(GError) error = NULL;

	if (fx->db == NULL)
		return;

	g_assert_false(axis_db_migrate_with(fx->pool, failing, G_N_ELEMENTS(failing), &error));
	assert_migration_error(error, "0002_index_bad", "nope");
	g_clear_error(&error);
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration", "1");

	g_assert_false(axis_db_migrate_with(fx->pool, two_statements, G_N_ELEMENTS(two_statements), &error));
	assert_migration_error(error, "0002_two", "multiple commands");
	assert_query(fx, "SELECT to_regclass('u') IS NULL AND to_regclass('v') IS NULL", "t");
	assert_query(fx, "SELECT string_agg(version::text, ',' ORDER BY version) FROM axis_schema_migration", "1");
	assert_lock_free(fx);
}

/* A migration that ends the transaction itself is not recorded and is
 * reported. */
static void
test_migration_ends_transaction(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration list[] = {
		M(1, "sneaky", "CREATE TABLE a (x integer);\nCOMMIT;\nCREATE TABLE b (x integer);\n")
	};
	g_autoptr(GError) error = NULL;

	if (fx->db == NULL)
		return;

	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "*");
	g_assert_false(axis_db_migrate_with(fx->pool, list, 1, &error));
	assert_migration_error(error, "0001_sneaky", "ended the transaction");
	assert_query(fx, "SELECT count(*) FROM axis_schema_migration", "0");
	assert_lock_free(fx);
}

/* statement_timeout is off while migrating, and back on afterwards. */
static void
test_statement_timeout_disabled(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration list[] = {
		M(1, "check_timeout",
			"DO $$ BEGIN\n"
			"  IF current_setting('statement_timeout') <> '0' THEN\n"
			"    RAISE EXCEPTION 'statement_timeout is %', current_setting('statement_timeout');\n"
			"  END IF;\n"
			"END $$;\n")
	};
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbResult) result = NULL;

	if (fx->db == NULL)
		return;

	g_assert_true(axis_db_migrate_with(fx->pool, list, 1, &error));
	g_assert_no_error(error);

	g_assert_true(axis_db_pool_exec(fx->pool, "SELECT current_setting('statement_timeout')",
		0, NULL, &result, &error));
	g_assert_cmpstr(axis_db_result_get_text(result, 0, 0), ==, "1min");
}

/* A list that breaks the rules is refused before the database is touched. */
static void
test_invalid_lists(Fixture *fx, gconstpointer data)
{
	static const AxisDbMigration backwards[] = {
		M(2, "b", "SELECT 1;"),
		M(1, "a", "SELECT 1;")
	};
	static const AxisDbMigration twice[] = {
		M(1, "a", "SELECT 1;"),
		M(1, "b", "SELECT 1;")
	};
	static const AxisDbMigration timed_first[] = {
		T(20261203162159, "t", "SELECT 1;"),
		M(1, "a", "SELECT 1;")
	};
	static const AxisDbMigration same_time[] = {
		T(20261203162159, "t", "SELECT 1;"),
		T(20261203162159, "u", "SELECT 1;")
	};
	static const AxisDbMigration numbered_too_high[] = {
		M(1000, "a", "SELECT 1;")
	};
	static const AxisDbMigration no_such_day[] = {
		T(20270229120000, "a", "SELECT 1;")
	};
	static const AxisDbMigration neither[] = {
		M(12345, "a", "SELECT 1;")
	};
	static const AxisDbMigration zero[] = {
		M(0, "a", "SELECT 1;")
	};
	static const AxisDbMigration bad_name[] = {
		M(1, "Bad-Name", "SELECT 1;")
	};
	static const AxisDbMigration flag_without_marker[] = {
		M_NOTX(1, "a", "SELECT 1;")
	};
	static const AxisDbMigration marker_without_flag[] = {
		M(1, "a", "-- axis:no-transaction\nSELECT 1;")
	};
	static const AxisDbMigration no_sql[] = {
		M(1, "a", NULL)
	};
	static const struct { const AxisDbMigration *list; guint n; const gchar *needle; } cases[] = {
		{ backwards, 2, "0001_a does not sort after 0002_b" },
		{ twice, 2, "0001_b does not sort after 0001_a" },
		{ timed_first, 2, "0001_a does not sort after 20261203162159_t" },
		{ same_time, 2, "each version once" },
		{ numbered_too_high, 1, "invalid name" },
		{ no_such_day, 1, "invalid name" },
		{ neither, 1, "invalid name" },
		{ zero, 1, "invalid name" },
		{ bad_name, 1, "invalid name" },
		{ flag_without_marker, 1, "marker" },
		{ marker_without_flag, 1, "marker" },
		{ no_sql, 1, "no SQL" }
	};
	guint i;

	if (fx->db == NULL)
		return;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_db_migrate_with(fx->pool, cases[i].list, cases[i].n, &error));
		assert_migration_error(error, cases[i].needle, NULL);
	}

	assert_query(fx, "SELECT to_regclass('axis_schema_migration') IS NULL", "t");
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/*
 * Spec (deployment): ready only at the expected schema version -- before
 * the migrations, after them, and when a newer build has migrated it.
 */
static void
test_check_current(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *files = NULL;
	g_autofree gchar *count = NULL;
	gint64 latest = axis_db_migrate_latest_version();

	if (fx->db == NULL)
		return;

	/* Nothing applied yet: not current. */
	g_assert_false(axis_db_migrate_check_current(fx->pool, 2000, &error));
	g_assert_nonnull(error);
	g_clear_error(&error);

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_cmpint(latest, >, AXIS_DB_MIGRATION_MAX_NUMBERED);
	count = q(fx, "SELECT max(version)::text FROM axis_schema_migration");
	files = g_strdup_printf("%" G_GINT64_FORMAT, latest);
	g_assert_cmpstr(count, ==, files);
	g_assert_true(axis_db_migrate_check_current(fx->pool, 2000, &error));
	g_assert_no_error(error);

	/* A newer build's migration, of a later time. */
	axis_test_db_exec(fx->db, "INSERT INTO axis_schema_migration (version, name, checksum) "
		"VALUES (99991231235959, 'from_a_newer_build', repeat('0', 64))");
	g_assert_false(axis_db_migrate_check_current(fx->pool, 2000, &error));
	g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION);
	g_assert_nonnull(strstr(error->message, "at version 99991231235959 and this build expects"));
	g_clear_error(&error);

	/* Spec: An unknown migration below the newest: the newest is this
	 * build's, and one more is recorded. */
	axis_test_db_exec(fx->db, "DELETE FROM axis_schema_migration WHERE version = 99991231235959");
	axis_test_db_exec(fx->db, "INSERT INTO axis_schema_migration (version, name, checksum) "
		"VALUES (20261203000000, 'made_up_unknown', repeat('0', 64))");
	g_assert_false(axis_db_migrate_check_current(fx->pool, 2000, &error));
	g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION);
	g_assert_nonnull(strstr(error->message, "a migration this build does not have"));
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/*
 * add-request-portal, slice P1 (task 1.1): 0083_requests.sql on a database
 * that has accounts already.  The accounts keep everything they had and get
 * the two switches off and no limit of their own; and the rules the tables
 * hold by themselves hold: one open request for a movie and for a season, a
 * season's "open" following its request's decision.
 */
static void
test_requests_on_accounts(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	g_autofree gchar *title = NULL;
	g_autofree gchar *accounts = NULL;
	const gchar *entry;
	gint64 requests_version = 0;
	guint i;

	if (fx->db == NULL)
		return;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	/* Every migration before the requests', as an older daemon applied them. */
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (g_strcmp0(name, "requests") == 0) {
			requests_version = version;
			break;
		}
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(before, migration);
	}
	g_assert_cmpint(requests_version, >, 1);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)before->data, before->len, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT to_regclass('request') IS NULL", "t");
	axis_test_db_exec(fx->db, "INSERT INTO app_user (username, password_hash, role, disabled, auth_epoch) VALUES"
		" ('root', '$argon2id$not-a-password', 'admin', false, 3), ('robin', '$argon2id$not-a-password', 'user', true, 7)");
	axis_test_db_exec(fx->db, "INSERT INTO meta_title (kind, title, provider, provider_id) VALUES"
		" ('film', 'A Made-Up Film', 'fixture', 'm1'), ('series', 'A Made-Up Series', 'fixture', 's1')");
	axis_test_db_exec(fx->db, "INSERT INTO web_session (token_hash, public_id, user_id, user_epoch, created_at,"
		" last_seen_at, client_address, user_agent) SELECT repeat('a', 64), 'AAAAAAAAAAAAAAAAAAAAAA', id, auth_epoch,"
		" now(), now(), '192.0.2.1', 'test' FROM app_user WHERE username = 'root'");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	/* Slice P2 (task 2.2), 0084_title_adult.sql and 0085_portal_api.sql on that
	 * database: a stored title's adult mark is not known (NULL: no provider's
	 * answer has said yet), a session that existed is one of the engine's
	 * interface, an account can be a requester, and only the three roles and
	 * the two kinds are taken. */
	assert_query(fx, "SELECT count(*) FILTER (WHERE adult IS NULL) || ' ' || count(*) FROM meta_title", "2 2");
	assert_query(fx, "SELECT kind FROM web_session", "web");
	axis_test_db_exec(fx->db, "INSERT INTO app_user (username, password_hash, role) VALUES"
		" ('quill', '$argon2id$not-a-password', 'requester')");
	axis_test_db_exec(fx->db, "DELETE FROM app_user WHERE username = 'quill'");
	assert_query(fx, "WITH tried AS (INSERT INTO portal_token (token_hash, created_by) VALUES (repeat('b', 64), 'root')"
		" RETURNING revoked_at IS NULL AND last_used_at IS NULL) SELECT count(*) FROM tried", "1");
	{
		static const gchar *const refused[] = {
			"INSERT INTO app_user (username, password_hash, role) VALUES ('wren', '$argon2id$not-a-password', 'owner')",
			"UPDATE web_session SET kind = 'other'",
			"INSERT INTO portal_token (token_hash, created_by) VALUES ('not-a-hash', 'root')",
			"INSERT INTO portal_token (token_hash, created_by) VALUES (repeat('b', 64), 'root')",
			"UPDATE portal_token SET revoked_at = now()",
			NULL
		};

		for (i = 0; refused[i] != NULL; i++) {
			g_autoptr(GError) local = NULL;

			g_assert_false(axis_db_pool_exec(fx->pool, refused[i], 0, NULL, NULL, &local));
			g_assert_nonnull(local);
		}
	}
	accounts = q(fx, "SELECT string_agg(username || ' ' || role || ' ' || disabled || ' ' || auth_epoch || ' ' ||"
		" request_auto_movies || ' ' || request_auto_series || ' ' || coalesce(request_movies_limit::text, '-') || ' '"
		" || coalesce(request_seasons_limit::text, '-'), ', ' ORDER BY username) FROM app_user");
	g_assert_cmpstr(accounts, ==, "robin user true 7 false false - -, root admin false 3 false false - -");

	/* One open request for a movie: a second is refused by the database. */
	axis_test_db_exec(fx->db, "INSERT INTO request (public_id, title_id, kind, requested_by, requested_name, created_at,"
		" counted_at) SELECT 'AAAAAAAAAAAAAAAAAAAAA1', t.id, 'movie', u.id, u.username, now(), now()"
		" FROM meta_title t, app_user u WHERE t.provider_id = 'm1' AND u.username = 'robin'");
	assert_query(fx, "WITH tried AS (INSERT INTO request (public_id, title_id, kind, requested_name, created_at,"
		" counted_at) SELECT 'AAAAAAAAAAAAAAAAAAAAA2', id, 'movie', 'robin', now(), now() FROM meta_title"
		" WHERE provider_id = 'm1' ON CONFLICT DO NOTHING RETURNING 1) SELECT count(*) FROM tried", "0");
	/* Declined, it is open no more, and the title can be asked for again. */
	axis_test_db_exec(fx->db, "UPDATE request SET decision = 'declined' WHERE public_id = 'AAAAAAAAAAAAAAAAAAAAA1'");
	assert_query(fx, "WITH tried AS (INSERT INTO request (public_id, title_id, kind, requested_name, created_at,"
		" counted_at) SELECT 'AAAAAAAAAAAAAAAAAAAAA2', id, 'movie', 'robin', now(), now() FROM meta_title"
		" WHERE provider_id = 'm1' ON CONFLICT DO NOTHING RETURNING 1) SELECT count(*) FROM tried", "1");

	/* One open request for a season; a season's "open" follows its request. */
	title = q(fx, "SELECT id::text FROM meta_title WHERE provider_id = 's1'");
	axis_test_db_exec(fx->db, "INSERT INTO request (public_id, title_id, kind, requested_name, created_at, counted_at)"
		" SELECT 'AAAAAAAAAAAAAAAAAAAAA3', id, 'series', 'robin', now(), now() FROM meta_title WHERE provider_id = 's1'");
	axis_test_db_exec(fx->db, "INSERT INTO request (public_id, title_id, kind, requested_name, created_at, counted_at)"
		" SELECT 'AAAAAAAAAAAAAAAAAAAAA4', id, 'series', 'robin', now(), now() FROM meta_title WHERE provider_id = 's1'");
	axis_test_db_exec(fx->db, "INSERT INTO request_season (request_id, title_id, season) SELECT id, title_id, 1"
		" FROM request WHERE public_id = 'AAAAAAAAAAAAAAAAAAAAA3'");
	assert_query(fx, "WITH tried AS (INSERT INTO request_season (request_id, title_id, season) SELECT id, title_id, 1"
		" FROM request WHERE public_id = 'AAAAAAAAAAAAAAAAAAAAA4' ON CONFLICT DO NOTHING RETURNING 1)"
		" SELECT count(*) FROM tried", "0");
	axis_test_db_exec(fx->db, "UPDATE request SET decision = 'withdrawn' WHERE public_id = 'AAAAAAAAAAAAAAAAAAAAA3'");
	assert_query(fx, "SELECT bool_or(open)::text FROM request_season", "false");
	assert_query(fx, "WITH tried AS (INSERT INTO request_season (request_id, title_id, season) SELECT id, title_id, 1"
		" FROM request WHERE public_id = 'AAAAAAAAAAAAAAAAAAAAA4' ON CONFLICT DO NOTHING RETURNING 1)"
		" SELECT count(*) FROM tried", "1");

	/* An account that is deleted leaves its requests, naming no one. */
	axis_test_db_exec(fx->db, "DELETE FROM app_user WHERE username = 'robin'");
	assert_query(fx, "SELECT count(*) FROM request WHERE public_id = 'AAAAAAAAAAAAAAAAAAAAA1'"
		" AND requested_by IS NULL AND requested_name = 'robin'", "1");
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/*
 * run-projection-orderings-estimates: 0093 on a database with a conversion
 * run in progress (a file done, a file waiting).  The run keeps the order its
 * list has (by saving), and each entry the estimate it was listed with, from
 * the estimator: no kind, no uncalibrated figure, not corrected.  The checks
 * hold for the rows written from then on.
 */
static void
test_run_orders_on_runs(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	g_autofree gchar *entries = NULL;
	const gchar *entry;
	gint64 version_of = 0;
	guint i;

	if (fx->db == NULL)
		return;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	/* Every migration before 0093, as an older daemon applied them. */
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (g_strcmp0(name, "run_projection_orderings_estimates") == 0) {
			version_of = version;
			break;
		}
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(before, migration);
	}
	g_assert_cmpint(version_of, ==, 93);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)before->data, before->len, &error));
	g_assert_no_error(error);
	/* A version of the built-in profile the migrations made. */
	axis_test_db_exec(fx->db, "INSERT INTO conversion_profile_revision (profile_id, number, name, definition, hash, origin)"
		" SELECT p.id, coalesce((SELECT max(r.number) FROM conversion_profile_revision r WHERE r.profile_id = p.id), 0) + 1,"
		" 'Space saver', '{}', encode(sha256(convert_to('{}', 'UTF8')), 'hex'), 'code'"
		" FROM conversion_profile p WHERE p.slug = 'space_saver'");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run (revision_id, scope, scope_text, created_by, state, started_by,"
		" started_at, listed_at) SELECT max(id), 'movies', 'Every movie library folder', 'alice', 'running', 'alice', now(),"
		" now() FROM conversion_profile_revision");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run_unit (run_id, position, unit_key, kind, rel_path, files, bytes,"
		" mid) SELECT id, p, 'f:' || p, 'movie', 'Movie ' || p || '.mkv', 1, 4000000000, 1500000000 FROM conversion_run,"
		" generate_series(1, 2) p");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run_entry (run_id, position, unit_position, unit_key, unit_kind,"
		" unit_path, rel_path, size, low, mid, high, state, outcome, result_size, settled_at)"
		" SELECT r.id, p, p, 'f:' || p, 'movie', 'Movie ' || p || '.mkv', 'Movie ' || p || '/Movie ' || p || '.mkv',"
		" 4000000000, 900000000, 1500000000, 2400000000, CASE WHEN p = 1 THEN 'done' ELSE 'waiting' END,"
		" CASE WHEN p = 1 THEN 'trial' END, CASE WHEN p = 1 THEN 1700000000 END, CASE WHEN p = 1 THEN now() END"
		" FROM conversion_run r, generate_series(1, 2) p");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT state || ' ' || ordering FROM conversion_run", "running saving");
	entries = q(fx, "SELECT string_agg(position || ' ' || state || ' ' || low || ' ' || mid || ' ' || high || ' '"
		" || coalesce(result_size::text, '-') || ' ' || coalesce(kind, '-') || ' ' || coalesce(prior_mid::text, '-')"
		" || ' ' || coalesce(model_mid::text, '-') || ' ' || coalesce(corrected_from::text, '-') || ' '"
		" || coalesce(trial_size::text, '-'), ', ' ORDER BY position)"
		" FROM conversion_run_entry");
	g_assert_cmpstr(entries, ==, "1 done 900000000 1500000000 2400000000 1700000000 - - - - -, "
		"2 waiting 900000000 1500000000 2400000000 - - - - - -");
	/* What the list job writes from now on, and what the checks refuse. */
	axis_test_db_exec(fx->db, "UPDATE conversion_run_entry SET kind = '1/software/h264/1080p/high', prior_mid = 1200000000,"
		" model_mid = 1500000000, corrected_from = 5, mid = 1800000000 WHERE position = 2");
	{
		static const gchar *const refused[] = {
			"UPDATE conversion_run SET ordering = 'fullest'",
			"UPDATE conversion_run_entry SET kind = 'h264 1080p' WHERE position = 2",
			"UPDATE conversion_run_entry SET kind = '1/software/h264/1080p/average' WHERE position = 2",
			"UPDATE conversion_run_entry SET kind = '1/h264/1080p/high' WHERE position = 2",
			"UPDATE conversion_run_entry SET kind = '1/cuda/h264/1080p/high' WHERE position = 2",
			"UPDATE conversion_run_entry SET trial_size = -1 WHERE position = 2",
			"UPDATE conversion_run_entry SET corrected_from = NULL WHERE position = 2",
			"UPDATE conversion_run_entry SET model_mid = 1500000000 WHERE position = 1",
			"UPDATE conversion_run_entry SET corrected_from = 0 WHERE position = 2",
			"UPDATE conversion_run_entry SET prior_mid = -1 WHERE position = 2",
			NULL
		};

		for (i = 0; refused[i] != NULL; i++) {
			g_autoptr(GError) local = NULL;

			if (axis_db_pool_exec(fx->pool, refused[i], 0, NULL, NULL, &local))
				g_error("not refused: %s", refused[i]);
			g_assert_nonnull(local);
		}
	}
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET ordering = 'fullest_volume'");
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET ordering = 'size'");
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/*
 * standing-conversion-runs: 0095 on a database with a conversion run in
 * progress (a file done, a file waiting) and one finished.  Neither stands,
 * each keeps its state, and no entry was added later.  The checks and the
 * indexes hold for the rows written from then on: a standing run needs the
 * kinds of library folder it claims and the folders it covers, replaces once
 * it is started, only a run that stands (or stood) is idle, and two live
 * standing runs never claim one kind.  Each refusal is the check it is meant
 * to be, not another constraint the row happens to break.
 */
static void
test_standing_on_runs(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	const gchar *entry;
	gint64 version_of = 0;
	guint i;

	if (fx->db == NULL)
		return;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	/* Every migration before 0095, as an older daemon applied them. */
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (g_strcmp0(name, "standing_conversion_runs") == 0) {
			version_of = version;
			break;
		}
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(before, migration);
	}
	g_assert_cmpint(version_of, ==, 95);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)before->data, before->len, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->db, "INSERT INTO conversion_profile_revision (profile_id, number, name, definition, hash, origin)"
		" SELECT p.id, coalesce((SELECT max(r.number) FROM conversion_profile_revision r WHERE r.profile_id = p.id), 0) + 1,"
		" 'Space saver', '{}', encode(sha256(convert_to('{}', 'UTF8')), 'hex'), 'code'"
		" FROM conversion_profile p WHERE p.slug = 'space_saver'");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run (revision_id, scope, scope_text, created_by, state, started_by,"
		" started_at, listed_at, outcome, confirmed_by, confirmed_at) SELECT max(id), 'movies', 'Every movie library folder',"
		" 'alice', 'running', 'alice', now(), now(), 'replace', 'alice', now() FROM conversion_profile_revision");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run (revision_id, scope, scope_text, created_by, state, started_by,"
		" started_at, listed_at, finished_at) SELECT max(id), 'tv', 'Every TV library folder', 'alice', 'finished',"
		" 'alice', now(), now(), now() FROM conversion_profile_revision");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run_unit (run_id, position, unit_key, kind, rel_path, files, bytes,"
		" mid) SELECT r.id, p, 'f:' || p, 'movie', 'Movie ' || p || '.mkv', 1, 4000000000, 1500000000 FROM conversion_run r,"
		" generate_series(1, 2) p WHERE r.scope = 'movies'");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run_entry (run_id, position, unit_position, unit_key, unit_kind,"
		" unit_path, rel_path, size, low, mid, high, state, outcome, result_size, settled_at)"
		" SELECT r.id, p, p, 'f:' || p, 'movie', 'Movie ' || p || '.mkv', 'Movie ' || p || '/Movie ' || p || '.mkv',"
		" 4000000000, 900000000, 1500000000, 2400000000, CASE WHEN p = 1 THEN 'done' ELSE 'waiting' END,"
		" CASE WHEN p = 1 THEN 'replace' END, CASE WHEN p = 1 THEN 1700000000 END, CASE WHEN p = 1 THEN now() END"
		" FROM conversion_run r, generate_series(1, 2) p WHERE r.scope = 'movies'");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT string_agg(scope || ' ' || state || ' ' || standing || ' ' || coalesce(standing_after::text,"
		" '-') || ' ' || looked_added || ' ' || coalesce(looked_at::text, '-'), ', ' ORDER BY id) FROM conversion_run",
		"movies running false - 0 -, tv finished false - 0 -");
	assert_query(fx, "SELECT count(*) FROM conversion_run_entry WHERE added_at IS NOT NULL OR waits_until IS NOT NULL", "0");
	assert_query(fx, "SELECT count(*) FROM conversion_run WHERE standing_roots IS NOT NULL OR held_from IS NOT NULL", "0");
	assert_query(fx, "SELECT string_agg(position || ' ' || state, ', ' ORDER BY position) FROM conversion_run_entry",
		"1 done, 2 waiting");

	/* What the checks and the indexes refuse from now on: each by the check
	 * conversion_run_standing (the tv run is finished, so no statement here
	 * meets the one running run's index first). */
	{
		static const gchar *const refused[] = {
			/* Standing, claiming no kind, or a kind that is none. */
			"UPDATE conversion_run SET standing = true, standing_roots = '{}' WHERE scope = 'movies'",
			"UPDATE conversion_run SET standing = true, standing_media = '{}', standing_roots = '{}' WHERE scope = 'movies'",
			"UPDATE conversion_run SET standing = true, standing_media = '{music}', standing_roots = '{}'"
			" WHERE scope = 'movies'",
			/* Standing, with no record of the folders it covers. */
			"UPDATE conversion_run SET standing = true, standing_media = '{movies}' WHERE scope = 'movies'",
			/* Idle, never standing. */
			"UPDATE conversion_run SET state = 'idle' WHERE scope = 'movies'",
			/* Standing and started making trials (paused, so that the one
			 * running run's index is not what refuses it). */
			"UPDATE conversion_run SET standing = true, standing_media = '{tv}', standing_roots = '{}', state = 'paused',"
			" outcome = 'trial', pause_code = 'person', pause_text = 'Paused by bob.' WHERE scope = 'tv'",
			/* Switched off, and standing still. */
			"UPDATE conversion_run SET standing = true, standing_media = '{movies}', standing_roots = '{}',"
			" standing_off_by = 'bob', standing_off_at = now() WHERE scope = 'movies'",
			"UPDATE conversion_run SET standing_off_by = 'bob' WHERE scope = 'movies'",
			"UPDATE conversion_run SET looked_added = -1 WHERE scope = 'movies'",
			/* Held from no place of the list. */
			"UPDATE conversion_run SET held_from = 0 WHERE scope = 'movies'",
			NULL
		};

		for (i = 0; refused[i] != NULL; i++) {
			g_autoptr(GError) local = NULL;

			if (axis_db_pool_exec(fx->pool, refused[i], 0, NULL, NULL, &local))
				g_error("not refused: %s", refused[i]);
			g_assert_error(local, AXIS_DB_ERROR, AXIS_DB_ERROR_QUERY);
			if (strstr(local->message, "\"conversion_run_standing\"") == NULL)
				g_error("refused by another constraint than conversion_run_standing: %s: %s", refused[i], local->message);
		}
	}
	/* A standing run that runs and replaces; then idle.  Switched off with
	 * files left, it may wait idle too, until it has converted them. */
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET standing = true, standing_media = '{movies}',"
		" standing_roots = '{}' WHERE scope = 'movies'");
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET state = 'idle' WHERE scope = 'movies'");
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET standing = false, standing_off_by = 'bob', standing_off_at = now()"
		" WHERE scope = 'movies'");
	assert_query(fx, "SELECT state || ' ' || standing FROM conversion_run WHERE scope = 'movies'", "idle false");
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET standing = true, standing_off_by = NULL, standing_off_at = NULL"
		" WHERE scope = 'movies'");
	/* A second live standing run claiming movies: refused by the index. */
	{
		g_autoptr(GError) local = NULL;

		g_assert_false(axis_db_pool_exec(fx->pool, "INSERT INTO conversion_run (revision_id, scope, root_ids, scope_text,"
			" created_by, standing, standing_media, standing_roots) SELECT revision_id, 'roots', '{1,2}', 'The library"
			" folders Films, Clips', 'bob', true, '{movies,other}', '{1,2}' FROM conversion_run WHERE scope = 'movies'", 0,
			NULL, NULL, &local));
		g_assert_error(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION);
	}
	/* Of another kind, or once the first is over: made. */
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run (revision_id, scope, root_ids, scope_text, created_by, standing,"
		" standing_media, standing_roots) SELECT revision_id, 'roots', '{2}', 'The library folder Clips', 'bob', true,"
		" '{other}', '{2}' FROM conversion_run WHERE scope = 'movies'");
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET state = 'finished', finished_at = now() WHERE scope = 'movies'");
	axis_test_db_exec(fx->db, "INSERT INTO conversion_run (revision_id, scope, scope_text, created_by, standing,"
		" standing_media, standing_roots) SELECT revision_id, 'movies', 'Every movie library folder', 'bob', true,"
		" '{movies}', '{}' FROM conversion_run WHERE scope = 'movies'");
	assert_query(fx, "SELECT count(*) FROM conversion_run WHERE standing", "3");
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

#define ADD(path, func) \
	g_test_add(path, Fixture, NULL, fixture_setup, func, fixture_teardown)

/*
 * profile-wait-then-settle: 0096 (a provisional number) on a database with a
 * film, monitored and not.  Neither row is written: their wanted_at is NULL,
 * which reads as when they were added.  From then on a row written has it,
 * switching monitoring on stamps it and switching it on again when it is on
 * does not, and a search may end "waiting" and nothing that is not an
 * outcome.
 */
static void
test_profile_wait_on_rows(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	const gchar *entry;
	gboolean found = FALSE;
	guint i;

	if (fx->db == NULL)
		return;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	/* Every migration before it, as an older daemon applied them. */
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (g_strcmp0(name, "profile_wait") == 0) {
			found = TRUE;
			break;
		}
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(before, migration);
	}
	g_assert_true(found);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)before->data, before->len, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->db, "INSERT INTO meta_title (kind, provider, provider_id, title) VALUES"
		" ('film', 'tmdb', '7001', 'Paper Lantern'), ('film', 'tmdb', '7002', 'The Long Lantern')");
	axis_test_db_exec(fx->db, "INSERT INTO movie (title_id, quality_profile_id, monitored, added_at)"
		" SELECT t.id, (SELECT id FROM quality_profile WHERE slug = 'balanced'), t.provider_id = '7001',"
		" now() - interval '30 days' FROM meta_title t");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT count(*) FROM movie WHERE wanted_at IS NULL", "2");
	assert_query(fx, "SELECT count(*) FROM movie WHERE coalesce(wanted_at, added_at) < now() - interval '29 days'", "2");
	/* Switched on: stamped; on again when on: as it was. */
	axis_test_db_exec(fx->db, "UPDATE movie SET monitored = true");
	assert_query(fx, "SELECT string_agg(t.provider_id || ' ' || (m.wanted_at IS NOT NULL AND m.wanted_at > now() -"
		" interval '1 minute'), ', ' ORDER BY t.provider_id) FROM movie m JOIN meta_title t ON t.id = m.title_id",
		"7001 false, 7002 true");
	/* A row written from now on has it. */
	axis_test_db_exec(fx->db, "INSERT INTO meta_title (kind, provider, provider_id, title) VALUES"
		" ('film', 'tmdb', '7003', 'Lantern Three')");
	axis_test_db_exec(fx->db, "INSERT INTO movie (title_id, quality_profile_id) SELECT id, (SELECT id FROM"
		" quality_profile WHERE slug = 'balanced') FROM meta_title WHERE provider_id = '7003'");
	assert_query(fx, "SELECT count(*) FROM movie WHERE wanted_at IS NOT NULL", "2");
	/* The outcome "waiting", and still nothing else. */
	axis_test_db_exec(fx->db, "INSERT INTO movie_search (movie_id, cause, finished_at, outcome) SELECT min(id),"
		" 'scheduled', now(), 'waiting' FROM movie");
	{
		g_autoptr(GError) local = NULL;

		g_assert_false(axis_db_pool_exec(fx->pool, "INSERT INTO movie_search (movie_id, cause, finished_at, outcome)"
			" SELECT min(id), 'scheduled', now(), 'patient' FROM movie", 0, NULL, NULL, &local));
		g_assert_nonnull(local);
		g_assert_nonnull(strstr(local->message, "movie_search_outcome"));
	}
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/*
 * plugin-data-written-at: 0103 on a database that holds values.  They get the
 * column with the time of the migration, none is written again that the
 * default did not give (neither the rows nor the file), a value written by an older
 * daemon's statement gets the default, and the new column is set by a write.
 */
static void
test_plugin_data_written_at(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	g_autofree gchar *file_before = NULL;
	const gchar *entry;
	gboolean found = FALSE;
	guint i;

	if (fx->db == NULL)
		return;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	/* Every migration before it, as an older daemon applied them. */
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (g_strcmp0(name, "plugin_data_written_at") == 0) {
			found = TRUE;
			break;
		}
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(before, migration);
	}
	g_assert_true(found);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)before->data, before->len, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT count(*) FROM information_schema.columns WHERE table_name = 'plugin_data'"
		" AND column_name = 'written_at'", "0");
	axis_test_db_exec(fx->db, "INSERT INTO plugin (id) VALUES ('lantern-notifier')");
	axis_test_db_exec(fx->db, "INSERT INTO plugin_data (plugin_id, key, value) VALUES"
		" ('lantern-notifier', 'last-seen', 'a'), ('lantern-notifier', 'tmp:settled:7', '1')");
	file_before = q(fx, "SELECT string_agg(key || ' ' || ctid::text || ' ' || xmin::text, ',' ORDER BY key)"
		" || '|' || pg_relation_filenode('plugin_data')::text FROM plugin_data");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	/* Both rows have the time of the migration, and are the rows they were. */
	assert_query(fx, "SELECT count(*) FROM plugin_data WHERE written_at > now() - interval '1 hour'", "2");
	/* Not written again, and not copied into a new file. */
	assert_query(fx, "SELECT string_agg(key || ' ' || ctid::text || ' ' || xmin::text, ',' ORDER BY key)"
		" || '|' || pg_relation_filenode('plugin_data')::text FROM plugin_data", file_before);
	assert_query(fx, "SELECT is_nullable FROM information_schema.columns WHERE table_name = 'plugin_data'"
		" AND column_name = 'written_at'", "NO");
	/* A statement as an older daemon wrote it. */
	axis_test_db_exec(fx->db, "INSERT INTO plugin_data (plugin_id, key, value) VALUES ('lantern-notifier', 'other', 'b')");
	assert_query(fx, "SELECT written_at IS NOT NULL FROM plugin_data WHERE key = 'other'", "t");
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/*
 * season-pack-fills-holes: series_candidate_fill_ids on a database with
 * three stored releases.  A row from before is not judged a fill (NULL), as
 * its words were not; one whose words say it was taken to fill a season (a
 * build of the change before the column) is a fill whose episodes were not
 * recorded ('{}').  The column is written by a search from then on, and its
 * check holds.
 */
static void
test_series_candidate_fill_ids(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	const gchar *entry;
	gboolean found = FALSE;
	guint i;

	if (fx->db == NULL)
		return;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	/* Every migration before it, as an older daemon applied them. */
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (g_strcmp0(name, "series_candidate_fill_ids") == 0) {
			found = TRUE;
			break;
		}
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(before, migration);
	}
	g_assert_true(found);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)before->data, before->len, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->db, "INSERT INTO meta_title (kind, provider, provider_id, title) VALUES"
		" ('series', 'tmdb', '7101', 'Harbour Lights')");
	axis_test_db_exec(fx->db, "INSERT INTO series (title_id, quality_profile_id, episode_source) SELECT id,"
		" (SELECT id FROM quality_profile WHERE slug = 'balanced'), 'tmdb-aired' FROM meta_title");
	axis_test_db_exec(fx->db, "INSERT INTO series_search (series_id, cause) SELECT id, 'scheduled' FROM series");
	axis_test_db_exec(fx->db, "INSERT INTO series_candidate (search_id, position, release_id, source_id, name, protocol,"
		" name_key, quality, match, match_text, accepted, safety) SELECT s.id, v.n, v.n, 1, v.name, 'usenet', v.name,"
		" 'bluray_1080p', 'match', v.said, v.n <> 3, false FROM series_search s, (VALUES"
		" (1, 'Harbour.Lights.S01.1080p.BluRay.x264-GAPS', 'it matches the series; it is the whole of season 1; it is"
		" taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is replaced: 5 files are kept,"
		" those of S01E01, S01E02, S01E03, S01E04 and S01E05'),"
		" (2, 'Harbour.Lights.S01.720p.WEB-DL.x264-GAPS', 'it matches the series; it is the whole of season 1'),"
		" (3, 'Harbour.Lights.S01E06.1080p.BluRay.x264-GAPS', 'it matches the series; it holds S01E06')) v(n, name,"
		" said)");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT string_agg(position || ':' || coalesce(fill_ids::text, '-'), ',' ORDER BY position)"
		" FROM series_candidate", "1:{},2:-,3:-");
	/* Written by a search from now on; at most as many as episode_ids. */
	axis_test_db_exec(fx->db, "UPDATE series_candidate SET fill_ids = '{11,12}' WHERE position = 2");
	assert_query(fx, "SELECT fill_ids::text FROM series_candidate WHERE position = 2", "{11,12}");
	{
		g_autoptr(GError) local = NULL;

		g_assert_false(axis_db_pool_exec(fx->pool, "UPDATE series_candidate SET fill_ids = (SELECT array_agg(n::bigint)"
			" FROM generate_series(1, 2001) n) WHERE position = 3", 0, NULL, NULL, &local));
		g_assert_nonnull(local);
		g_assert_nonnull(strstr(local->message, "series_candidate_fill_ids"));
	}
	assert_query(fx, "SELECT convalidated::text FROM pg_constraint WHERE conname = 'series_candidate_fill_ids'", "true");
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

/*
 * notice-grouping: the webhook plugin's destinations in use group repeated
 * events by title after the migration, as a new one does; one set to Off
 * stays Off, one not in use gets nothing, and another plugin's settings are
 * left as they are.  download.failure is there, with its check.
 */
static void
test_notice_grouping(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	const gchar *entry;
	gboolean found = FALSE;
	guint i;

	if (fx->db == NULL)
		return;

	dir = g_dir_open(AXIS_MIGRATION_DIR, 0, &error);
	g_assert_no_error(error);
	while ((entry = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(files, g_strdup(entry));
	g_ptr_array_sort_values(files, (GCompareFunc)strcmp);
	/* Every migration before it, as an older daemon applied them. */
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, file, NULL);
		AxisDbMigration migration;
		gchar *contents = NULL;
		gchar *name = NULL;
		gint64 version = 0;

		g_assert_true(axis_db_migration_parse_filename(file, &version, &name));
		g_ptr_array_add(keep, name);
		if (g_strcmp0(name, "notice_grouping") == 0) {
			found = TRUE;
			break;
		}
		g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
		g_ptr_array_add(keep, contents);
		memset(&migration, 0, sizeof(migration));
		migration.version = version;
		migration.name = name;
		migration.sql = contents;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(contents);
		g_array_append_val(before, migration);
	}
	g_assert_true(found);
	g_assert_true(axis_db_migrate_with(fx->pool, (const AxisDbMigration *)before->data, before->len, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->db, "INSERT INTO plugin (id, settings) VALUES ('webhook', '{\"url\": \"https://ntfy.example.com/a\","
		" \"kind\": \"ntfy\", \"url_2\": \"https://ntfy.example.com/b\", \"group_2\": \"Off\", \"url_3\": \"\","
		" \"events_4\": \"download.failed\"}'), ('lantern-notifier', '{\"url\": \"https://ntfy.example.com/c\"}')");

	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	assert_query(fx, "SELECT settings ->> 'group' FROM plugin WHERE id = 'webhook'", "By title");
	assert_query(fx, "SELECT settings ->> 'group_2' FROM plugin WHERE id = 'webhook'", "Off");
	assert_query(fx, "SELECT count(*) FROM plugin, jsonb_object_keys(settings) k WHERE id = 'webhook'"
		" AND k IN ('group_3', 'group_4', 'group_5')", "0");
	assert_query(fx, "SELECT settings::text FROM plugin WHERE id = 'lantern-notifier'",
		"{\"url\": \"https://ntfy.example.com/c\"}");
	assert_query(fx, "SELECT convalidated::text FROM pg_constraint WHERE conname = 'download_failure'", "true");
	assert_query(fx, "SELECT count(*) FROM pg_proc WHERE proname IN ('plugin_grab_facts', 'plugin_import_facts',"
		" 'plugin_series_missing')", "3");
	assert_lock_free(fx);
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->pool), ==, 0);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD("/db/migrate/builtin-from-empty", test_builtin_from_empty);
	ADD("/db/migrate/builtin-again", test_builtin_again);
	ADD("/db/migrate/failing-migration", test_failing_migration);
	ADD("/db/migrate/concurrent-runners", test_concurrent_runners);
	ADD("/db/migrate/waits-for-lock", test_waits_for_lock);
	ADD("/db/migrate/edited-checksum", test_edited_checksum);
	ADD("/db/migrate/renamed", test_renamed);
	ADD("/db/migrate/newer-database", test_newer_database);
	ADD("/db/migrate/out-of-order", test_out_of_order);
	ADD("/db/migrate/renamed-after-applied", test_renamed_after_applied);
	ADD("/db/migrate/timed-after-numbered", test_timed_after_numbered);
	ADD("/db/migrate/carry-over", test_carry_over);
	ADD("/db/migrate/carry-over-interrupted", test_carry_over_interrupted);
	ADD("/db/migrate/no-transaction-marker", test_no_transaction_marker);
	ADD("/db/migrate/no-transaction-failures", test_no_transaction_failures);
	ADD("/db/migrate/migration-ends-transaction", test_migration_ends_transaction);
	ADD("/db/migrate/statement-timeout-disabled", test_statement_timeout_disabled);
	ADD("/db/migrate/invalid-lists", test_invalid_lists);
	ADD("/db/migrate/check-current", test_check_current);
	ADD("/db/migrate/requests-on-accounts", test_requests_on_accounts);
	ADD("/db/migrate/run-orders-on-runs", test_run_orders_on_runs);
	ADD("/db/migrate/standing-on-runs", test_standing_on_runs);
	ADD("/db/migrate/profile-wait-on-rows", test_profile_wait_on_rows);
	ADD("/db/migrate/plugin-data-written-at", test_plugin_data_written_at);
	ADD("/db/migrate/series-candidate-fill-ids", test_series_candidate_fill_ids);
	ADD("/db/migrate/notice-grouping", test_notice_grouping);

	return g_test_run();
}
