/*
 * axis-db-migrate.c - schema migrations
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * One run, on one connection held throughout:
 *
 *   1. statement_timeout and lock_timeout off for this session (a migration
 *      may be long, and may wait for the locks of a backup that runs), and
 *      with them the client deadline (axis-db-conn.c)
 *   2. pg_advisory_lock(AXIS_DB_MIGRATION_LOCK_KEY), waiting if another
 *      runner holds it; a second runner then finds the work done
 *   3. create axis_schema_migration if missing (the lock makes this safe)
 *   4. verify the whole recorded history before applying anything: it must
 *      be the first migrations of the list, by version, name and checksum
 *   5. apply each pending migration, in the list's order, with its
 *      bookkeeping row
 *   6. unlock; the connection is closed on release, so neither the lock
 *      nor the changed setting can outlive the run whatever happened
 */

#include "db/axis-db-migrate.h"
#include "db/axis-db-error.h"
#include "db/axis-db-private.h"
#include "axis-migrations-resource.h"

#include <stdlib.h>
#include <string.h>

#define RESOURCE_DIR "/axis/migrations/"

/* A version is a bigint: a timed one has fourteen digits.  A table that a
 * build from before timed names created has an integer, which the first
 * timed migration (20261203162159_migration_names_by_time.sql) widens in
 * its own transaction, before its own row is written. */
static const gchar create_table_sql[] =
	"CREATE TABLE " AXIS_DB_MIGRATION_TABLE " ("
	" version bigint PRIMARY KEY CHECK (version > 0),"
	" name text NOT NULL,"
	" checksum text NOT NULL,"
	" applied_at timestamptz NOT NULL DEFAULT now()"
	")";

/*
 * The migrations compiled into this binary
 */

typedef struct
{
	GArray    *migrations;	/* of AxisDbMigration */
	GPtrArray *strings;	/* what the migrations point into */
} Builtin;

static void
builtin_clear(Builtin *builtin)
{
	if (builtin->migrations != NULL)
		g_array_unref(builtin->migrations);
	if (builtin->strings != NULL)
		g_ptr_array_unref(builtin->strings);
}

static int
compare_names(
	const void *a,
	const void *b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

static gboolean
builtin_load(
	Builtin  *builtin,
	GError  **error
){
	static gsize registered = 0;
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) children = NULL;
	GResource *resource;
	guint n;
	guint i;

	if (g_once_init_enter(&registered)) {
		axis_migrations_register_resource();
		g_once_init_leave(&registered, 1);
	}
	resource = axis_migrations_get_resource();

	builtin->migrations = g_array_new(FALSE, TRUE, sizeof(AxisDbMigration));
	builtin->strings = g_ptr_array_new_with_free_func(g_free);

	children = g_resource_enumerate_children(resource, RESOURCE_DIR,
		G_RESOURCE_LOOKUP_FLAGS_NONE, &local);
	if (children == NULL) {
		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"no migrations are compiled into this binary: %s", local->message);
		return FALSE;
	}

	n = g_strv_length(children);
	qsort(children, n, sizeof(children[0]), compare_names);

	for (i = 0; i < n; i++) {
		g_autofree gchar *path = g_strconcat(RESOURCE_DIR, children[i], NULL);
		g_autoptr(GBytes) bytes = NULL;
		AxisDbMigration migration;
		gconstpointer data;
		gchar *name = NULL;
		gchar *sql;
		gsize size;

		memset(&migration, 0, sizeof(migration));
		if (!axis_db_migration_parse_filename(children[i], &migration.version, &name)) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"compiled-in migration '%s' has a bad name", children[i]);
			return FALSE;
		}
		g_ptr_array_add(builtin->strings, name);

		bytes = g_resource_lookup_data(resource, path, G_RESOURCE_LOOKUP_FLAGS_NONE, &local);
		if (bytes == NULL) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"cannot read compiled-in migration %s: %s", children[i], local->message);
			return FALSE;
		}

		/* The checksum covers the exact bytes, so a NUL inside (which
		 * the string API would cut at) is refused. */
		data = g_bytes_get_data(bytes, &size);
		if (size > 0 && memchr(data, '\0', size) != NULL) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"compiled-in migration %s contains a NUL byte", children[i]);
			return FALSE;
		}
		sql = g_strndup(data, size);
		g_ptr_array_add(builtin->strings, sql);

		migration.name = name;
		migration.sql = sql;
		migration.no_transaction = axis_db_migration_has_no_transaction_marker(sql);
		g_array_append_val(builtin->migrations, migration);
	}

	return TRUE;
}

/*
 * Checks before touching the database
 */

/* "0101_plugins", "20261203162159_made_up": a migration as its file name
 * says it, without ".sql". */
static gchar *
describe(
	gint64       version,
	const gchar *name
){
	g_autofree gchar *digits = axis_db_migration_format_version(version);

	return g_strdup_printf("%s_%s", digits, name != NULL ? name : "");
}

static gboolean
validate_list(
	const AxisDbMigration  *migrations,
	guint                   n,
	GError                **error
){
	guint i;

	for (i = 0; i < n; i++) {
		const AxisDbMigration *m = &migrations[i];
		g_autofree gchar *filename = NULL;
		g_autofree gchar *what = describe(m->version, m->name);
		gint64 parsed = 0;

		/* The version and the name written as a file name must parse back
		 * to the same version: either form, nothing else. */
		filename = g_strdup_printf("%s.sql", what);
		if (m->name == NULL || !axis_db_migration_parse_filename(filename, &parsed, NULL) ||
		    parsed != m->version) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"migration %u of the list, version %" G_GINT64_FORMAT ", has an invalid name '%s'",
				i + 1, m->version, m->name != NULL ? m->name : "(null)");
			return FALSE;
		}

		if (i > 0 && m->version <= migrations[i - 1].version) {
			g_autofree gchar *before = describe(migrations[i - 1].version, migrations[i - 1].name);

			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"migrations must be in the order of their names, each version once: %s does not "
				"sort after %s", what, before);
			return FALSE;
		}

		if (m->sql == NULL) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"migration %s has no SQL", what);
			return FALSE;
		}

		if (!m->no_transaction != !axis_db_migration_has_no_transaction_marker(m->sql)) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"migration %s: no_transaction does not match the '%s' marker",
				what, AXIS_DB_NO_TRANSACTION_MARKER);
			return FALSE;
		}
	}

	return TRUE;
}

/*
 * Steps of a run
 */

static gboolean
take_lock(
	AxisDbConn  *conn,
	const gchar *key,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	gboolean locked = FALSE;

	params[0] = key;
	if (!axis_db_conn_exec(conn, "SELECT pg_try_advisory_lock($1::bigint)", 1, params, &result, error))
		return FALSE;
	if (!axis_db_result_get_boolean(result, 0, 0, &locked)) {
		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"unexpected answer from pg_try_advisory_lock()");
		return FALSE;
	}
	if (locked)
		return TRUE;

	g_message("another process is migrating the database; waiting for it to finish");
	return axis_db_conn_exec(conn, "SELECT pg_advisory_lock($1::bigint)", 1, params, NULL, error);
}

static void
drop_lock(
	AxisDbConn  *conn,
	const gchar *key
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *params[1];
	gboolean unlocked = FALSE;

	/* A transaction left open by a failure would make the unlock fail
	 * too; rollback is a no-op when there is none. */
	axis_db_conn_rollback(conn, NULL);

	params[0] = key;
	if (!axis_db_conn_exec(conn, "SELECT pg_advisory_unlock($1::bigint)", 1, params, &result, &local)) {
		/* The connection is closed on release, which ends the session
		 * and with it the lock. */
		g_debug("cannot release the migration lock (the session will end anyway): %s",
			local->message);
		return;
	}
	if (!axis_db_result_get_boolean(result, 0, 0, &unlocked) || !unlocked)
		g_warning("the migration lock was not held when the run ended");
}

static gboolean
ensure_table(
	AxisDbConn  *conn,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gboolean exists = FALSE;

	if (!axis_db_conn_exec(conn,
	                       "SELECT to_regclass('" AXIS_DB_MIGRATION_TABLE "') IS NOT NULL",
	                       0, NULL, &result, error))
		return FALSE;
	if (!axis_db_result_get_boolean(result, 0, 0, &exists)) {
		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"unexpected answer from to_regclass()");
		return FALSE;
	}
	if (exists)
		return TRUE;

	g_info("creating table " AXIS_DB_MIGRATION_TABLE);
	return axis_db_conn_exec(conn, create_table_sql, 0, NULL, NULL, error);
}

/* The index of the migration whose version is @version in @migrations
 * (ascending), or -1. */
static gint
find_version(
	const AxisDbMigration *migrations,
	guint                  n,
	gint64                 version
){
	guint low = 0;
	guint high = n;

	while (low < high) {
		guint mid = low + (high - low) / 2;

		if (migrations[mid].version == version)
			return (gint)mid;
		if (migrations[mid].version < version)
			low = mid + 1;
		else
			high = mid;
	}
	return -1;
}

/*
 * A database that records migrations this build does not have, at the rows
 * @found marks -1: were they renamed after the database applied them?  That
 * is how a migration that reached main out of order is mended (design.md of
 * migration-names-by-time): the build that mends it keeps the file's bytes
 * and gives it a later time, and an installation that applied it under the
 * old name has its record moved by hand.  Says so, with the statement, when
 * every unknown row has the checksum of a migration of this build whose
 * version is not recorded, the other rows agree with this build, and the
 * record so moved would be exactly this build's first migrations, as
 * verify_history() wants; NULL otherwise.  It
 * only writes a message: nothing is changed.
 */
static gchar *
renamed_hint(
	AxisDbResult           *result,
	guint                   rows,
	const gint             *found,
	const AxisDbMigration  *migrations,
	guint                   n
){
	g_autofree gchar **checksums = g_new0(gchar *, n + 1);
	g_autofree gboolean *taken = g_new0(gboolean, MAX(n, 1));
	g_autoptr(GString) statements = g_string_new(NULL);
	g_autofree gchar *first_old = NULL;
	g_autofree gchar *first_new = NULL;
	gchar *hint = NULL;
	guint i;
	guint j;

	/* The record so moved must be this build's first migrations: every row
	 * at a distinct place before @rows, and every row this build has with
	 * its name and its bytes (or the next start refuses it anyway). */
	for (i = 0; i < rows; i++) {
		const AxisDbMigration *m;

		if (found[i] < 0)
			continue;
		if (found[i] >= (gint)rows)
			goto out;
		m = &migrations[found[i]];
		if (checksums[found[i]] == NULL)
			checksums[found[i]] = axis_db_migration_checksum(m->sql);
		if (g_strcmp0(axis_db_result_get_text(result, i, 1), m->name) != 0 ||
		    g_strcmp0(axis_db_result_get_text(result, i, 2), checksums[found[i]]) != 0)
			goto out;
		taken[found[i]] = TRUE;
	}

	for (i = 0; i < rows; i++) {
		const gchar *recorded_checksum = axis_db_result_get_text(result, i, 2);
		gint64 version = 0;
		gint place = -1;

		if (found[i] >= 0)
			continue;
		axis_db_result_get_int64(result, i, 0, &version);
		for (j = 0; j < n && place < 0; j++) {
			if (taken[j])
				continue;
			if (checksums[j] == NULL)
				checksums[j] = axis_db_migration_checksum(migrations[j].sql);
			if (g_strcmp0(recorded_checksum, checksums[j]) == 0)
				place = (gint)j;
		}
		/* None, or one this build has after a migration that the database
		 * does not record. */
		if (place < 0 || place >= (gint)rows)
			goto out;
		taken[place] = TRUE;
		if (first_old == NULL) {
			first_old = describe(version, axis_db_result_get_text(result, i, 1));
			first_new = describe(migrations[place].version, migrations[place].name);
		}
		g_string_append_printf(statements,
			" UPDATE " AXIS_DB_MIGRATION_TABLE " SET version = %" G_GINT64_FORMAT ", name = '%s'"
			" WHERE version = %" G_GINT64_FORMAT ";",
			migrations[place].version, migrations[place].name, version);
	}
	if (first_old == NULL)
		goto out;

	hint = g_strdup_printf(
		"the database records migration %s, which this build of Axis has, with the same "
		"contents, as %s: the migration was renamed after this database applied it, which is "
		"how a migration that reached main out of order is mended. Nothing was applied. To go "
		"on with this build, back up the database, stop every Axis that uses it, and move the "
		"record in one transaction: BEGIN;%s COMMIT; "
		"(docs/14-back-up-restore-and-repair-the-database.md, "
		"\"A migration renamed after it was applied\")",
		first_old, first_new, statements->str);
out:
	for (j = 0; j < n; j++)
		g_free(checksums[j]);
	return hint;
}

/* Checks the recorded history against @migrations; on success sets
 * @n_applied to how many are already applied, which are always the first
 * ones. */
static gboolean
verify_history(
	AxisDbConn             *conn,
	const AxisDbMigration  *migrations,
	guint                   n,
	guint                  *n_applied,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gint *found = NULL;
	guint rows;
	guint i;

	if (!axis_db_conn_exec(conn,
	                       "SELECT version, name, checksum FROM " AXIS_DB_MIGRATION_TABLE
	                       " ORDER BY version",
	                       0, NULL, &result, error))
		return FALSE;

	rows = axis_db_result_get_n_rows(result);
	found = g_new0(gint, MAX(rows, 1));

	/* First the most important refusal: a newer binary has been here (or
	 * one with a migration that this one does not have). */
	for (i = 0; i < rows; i++) {
		gint64 version = 0;

		if (!axis_db_result_get_int64(result, i, 0, &version)) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				AXIS_DB_MIGRATION_TABLE " holds a version that is not a number");
			return FALSE;
		}
		found[i] = find_version(migrations, n, version);
	}
	for (i = 0; i < rows; i++) {
		g_autofree gchar *what = NULL;
		g_autofree gchar *hint = NULL;
		gint64 version = 0;

		if (found[i] >= 0)
			continue;
		hint = renamed_hint(result, rows, found, migrations, n);
		if (hint != NULL) {
			g_set_error_literal(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION, hint);
			return FALSE;
		}
		axis_db_result_get_int64(result, i, 0, &version);
		what = describe(version, axis_db_result_get_text(result, i, 1));
		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"the database records migration %s, which this build of Axis does not have: "
			"the database was written by a newer version of Axis, or by a build with a "
			"migration that this one lacks. Run that version, or restore a backup taken "
			"before it", what);
		return FALSE;
	}

	for (i = 0; i < rows; i++) {
		const AxisDbMigration *m = &migrations[found[i]];
		g_autofree gchar *checksum = NULL;
		g_autofree gchar *what = describe(m->version, m->name);
		const gchar *recorded_name;
		const gchar *recorded_checksum;

		recorded_name = axis_db_result_get_text(result, i, 1);
		recorded_checksum = axis_db_result_get_text(result, i, 2);
		checksum = axis_db_migration_checksum(m->sql);

		if (g_strcmp0(recorded_name, m->name) != 0) {
			g_autofree gchar *digits = axis_db_migration_format_version(m->version);

			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"migration %s was applied as '%s' but this build calls it '%s': "
				"applied migrations must never be renamed or replaced",
				digits, recorded_name != NULL ? recorded_name : "", m->name);
			return FALSE;
		}
		if (g_strcmp0(recorded_checksum, checksum) != 0) {
			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"migration %s has been changed since it was applied (the database "
				"records checksum %s, this build has %s): applied migrations must never "
				"be edited; put the change in a new migration",
				what, recorded_checksum != NULL ? recorded_checksum : "(none)", checksum);
			return FALSE;
		}
	}

	/* Every recorded version is one of the list's, once (the primary key),
	 * and the rows are in the list's order: they are its first ones exactly
	 * when the i-th row is the i-th migration.  Otherwise a migration that is
	 * not applied sorts before one that is, and applying it now would apply
	 * them in another order than a new database has. */
	for (i = 0; i < rows; i++) {
		if (found[i] != (gint)i) {
			g_autofree gchar *missing = describe(migrations[i].version, migrations[i].name);
			g_autofree gchar *newest = describe(migrations[found[rows - 1]].version,
				migrations[found[rows - 1]].name);

			g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"migration %s is not applied, but %s, which sorts after it, is: applying it now "
				"would apply the migrations in another order than a new installation does. This "
				"build breaks the rule that a new migration sorts after every migration already "
				"released. Go on with the build you ran before: the build that mends this gives the "
				"migration a later time. If you built this one, give the migration a later time "
				"(make new-migration) and build again", missing, newest);
			return FALSE;
		}
	}

	*n_applied = rows;
	return TRUE;
}

static gboolean
record(
	AxisDbConn             *conn,
	const AxisDbMigration  *m,
	GError                **error
){
	g_autofree gchar *version = g_strdup_printf("%" G_GINT64_FORMAT, m->version);
	g_autofree gchar *checksum = axis_db_migration_checksum(m->sql);
	const gchar *params[3];

	params[0] = version;
	params[1] = m->name;
	params[2] = checksum;

	return axis_db_conn_exec(conn,
		"INSERT INTO " AXIS_DB_MIGRATION_TABLE " (version, name, checksum) VALUES ($1, $2, $3)",
		3, params, NULL, error);
}

static gboolean
apply(
	AxisDbConn             *conn,
	const AxisDbMigration  *m,
	GError                **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *what = describe(m->version, m->name);
	gint64 start = g_get_monotonic_time();

	/* What a migration changes is not news: the plugins' triggers write no
	 * event for it (0101_plugins.sql, plugin_wants()).  Set for the session,
	 * so that it holds outside a transaction too, and reset after. */
	if (!axis_db_conn_run(conn, "SET axis.migrating = 'on'", 0, NULL, FALSE, -1, NULL, &local))
		goto fail;
	if (m->no_transaction) {
		/* One statement, outside any transaction (the extended protocol
		 * refuses more than one); recorded only once it has worked. */
		if (!axis_db_conn_run(conn, m->sql, 0, NULL, FALSE, -1, NULL, &local))
			goto fail;
		if (!record(conn, m, &local))
			goto fail;
	} else {
		if (!axis_db_conn_begin(conn, &local))
			goto fail;
		if (!axis_db_conn_run(conn, m->sql, 0, NULL, TRUE, -1, NULL, &local))
			goto fail;
		if (axis_db_conn_get_transaction_status(conn) != PQTRANS_INTRANS) {
			g_set_error(&local, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
				"it ended the transaction itself (COMMIT or ROLLBACK in the file), "
				"so it may be partly applied; migrations must not manage transactions");
			goto fail;
		}
		if (!record(conn, m, &local))
			goto fail;
		if (!axis_db_conn_commit(conn, &local))
			goto fail;
	}

	(void)axis_db_conn_run(conn, "RESET axis.migrating", 0, NULL, FALSE, -1, NULL, NULL);
	g_info("applied migration %s in %" G_GINT64_FORMAT " ms",
		what, (g_get_monotonic_time() - start) / 1000);
	return TRUE;

fail:
	axis_db_conn_rollback(conn, NULL);
	(void)axis_db_conn_run(conn, "RESET axis.migrating", 0, NULL, FALSE, -1, NULL, NULL);
	g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
		"migration %s failed: %s", what, local->message);
	return FALSE;
}

gboolean
axis_db_migrate_with(
	AxisDbPool             *pool,
	const AxisDbMigration  *migrations,
	guint                   n_migrations,
	GError                **error
){
	g_autofree gchar *key = NULL;
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn;
	gboolean locked = FALSE;
	gboolean ok = FALSE;
	guint n_applied = 0;
	guint i;

	g_return_val_if_fail(pool != NULL, FALSE);
	g_return_val_if_fail(n_migrations == 0 || migrations != NULL, FALSE);

	if (!validate_list(migrations, n_migrations, error))
		return FALSE;

	conn = axis_db_pool_acquire(pool, error);
	if (conn == NULL)
		return FALSE;

	/* The settings and the lock below belong to this session; closing
	 * it afterwards guarantees neither outlives the run. */
	axis_db_conn_set_close_on_release(conn);

	key = g_strdup_printf("%" G_GINT64_FORMAT, AXIS_DB_MIGRATION_LOCK_KEY);

	if (!axis_db_conn_set_session_timeouts(conn, 0, 0, &local) ||
	    !take_lock(conn, key, &local)) {
		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"cannot start migrating the database: %s", local->message);
		goto out;
	}
	locked = TRUE;

	if (!ensure_table(conn, &local)) {
		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"cannot create " AXIS_DB_MIGRATION_TABLE ": %s", local->message);
		goto out;
	}

	if (!verify_history(conn, migrations, n_migrations, &n_applied, error))
		goto out;

	for (i = n_applied; i < n_migrations; i++) {
		if (!apply(conn, &migrations[i], error))
			goto out;
	}

	{
		g_autofree gchar *from = axis_db_migration_format_version(n_applied > 0 ?
			migrations[n_applied - 1].version : 0);
		g_autofree gchar *to = axis_db_migration_format_version(n_migrations > 0 ?
			migrations[n_migrations - 1].version : 0);

		if (n_applied == n_migrations)
			g_info("database schema is up to date at version %s", to);
		else
			g_info("database schema migrated from version %s to %s (%u applied)", from, to,
				n_migrations - n_applied);
	}
	ok = TRUE;

out:
	if (locked)
		drop_lock(conn, key);
	axis_db_pool_release(pool, conn);

	return ok;
}

/* The newest version compiled into this binary and how many there are,
 * read once; both 0 when none can be read. */
typedef struct
{
	gint64 latest;
	guint  count;
} BuiltinSummary;

static const BuiltinSummary *
builtin_summary(void)
{
	static BuiltinSummary summary;
	static gsize done = 0;

	if (g_once_init_enter(&done)) {
		Builtin builtin;

		memset(&builtin, 0, sizeof(builtin));
		if (builtin_load(&builtin, NULL) && builtin.migrations->len > 0) {
			summary.count = builtin.migrations->len;
			summary.latest = g_array_index(builtin.migrations, AxisDbMigration,
				builtin.migrations->len - 1).version;
		}
		builtin_clear(&builtin);
		g_once_init_leave(&done, 1);
	}

	return &summary;
}

gint64
axis_db_migrate_latest_version(void)
{
	return builtin_summary()->latest;
}

gboolean
axis_db_migrate_check_current(
	AxisDbPool  *pool,
	guint        timeout_ms,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const BuiltinSummary *expected = builtin_summary();
	gint64 recorded = 0;
	gint64 count = 0;

	g_return_val_if_fail(pool != NULL, FALSE);

	if (!axis_db_pool_query_bounded(pool,
	                                "SELECT coalesce(max(version), 0), count(*) FROM " AXIS_DB_MIGRATION_TABLE,
	                                timeout_ms, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) != 1 || !axis_db_result_get_int64(result, 0, 0, &recorded) ||
	    !axis_db_result_get_int64(result, 0, 1, &count)) {
		g_set_error_literal(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"the schema version cannot be read");
		return FALSE;
	}
	if (recorded != expected->latest) {
		g_autofree gchar *at = axis_db_migration_format_version(recorded);
		g_autofree gchar *wanted = axis_db_migration_format_version(expected->latest);

		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"the database's schema is at version %s and this build expects %s", at, wanted);
		return FALSE;
	}
	/* The newest is this build's, and the start's check made the rows the
	 * first migrations of this build's list: a count that differs is a
	 * migration this build does not have, recorded since. */
	if (count != (gint64)expected->count) {
		g_autofree gchar *at = axis_db_migration_format_version(recorded);

		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_MIGRATION,
			"the database records %" G_GINT64_FORMAT " migrations up to version %s, and this build "
			"has %u: it records a migration this build does not have", count, at, expected->count);
		return FALSE;
	}

	return TRUE;
}

gboolean
axis_db_migrate(
	AxisDbPool  *pool,
	GError     **error
){
	Builtin builtin;
	gboolean ok;

	g_return_val_if_fail(pool != NULL, FALSE);

	memset(&builtin, 0, sizeof(builtin));
	if (!builtin_load(&builtin, error)) {
		builtin_clear(&builtin);
		return FALSE;
	}

	ok = axis_db_migrate_with(pool,
		(const AxisDbMigration *)(gpointer)builtin.migrations->data,
		builtin.migrations->len, error);
	builtin_clear(&builtin);

	return ok;
}
