/*
 * axis-db-retry.c - work run again after a deadlock, a serialization failure
 * or a lock not had in time
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * PostgreSQL ends one of two transactions that wait for each other (a
 * deadlock), one that cannot be serialized with another, and one whose wait
 * for a lock ran past lock_timeout.  In each case the other side carries on,
 * and the same work, in a new transaction a moment later, usually succeeds.
 * The helpers here do that for work that is safe to run again
 * (axis-db-conn.h, AxisDbWork): a few times, with a short wait drawn at
 * random so that two that met do not meet again at once.
 *
 * The record of a step already taken outside the database (a file moved on
 * a disk) is made the same way, and one whose answer was lost is not taken
 * for failed: whether it is there is read on another connection first
 * (axis_db_pool_record()).
 */

#include "db/axis-db-conn.h"
#include "db/axis-db-error.h"
#include "db/axis-db-pool.h"
#include "db/axis-db-private.h"

#include <string.h>

/* At most one warning a minute for each operation whose attempts ran out. */
#define WARN_EVERY_US (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)

/* Operations remembered for that; more are warned about every time. */
#define WARN_MAX_KEYS 256

typedef struct
{
	gint64 last_us;		/* when the last warning was logged */
	guint  quiet;		/* exhausted since, not logged */
} Warned;

static GMutex warn_lock;
static GHashTable *warned;	/* (warn_lock) operation -> Warned */

/* The one warning for @what whose attempts ran out, unless one was logged
 * less than a minute ago; then it is counted, and told with the next. */
static void
warn_exhausted(
	const gchar  *what,
	guint         attempts,
	const GError *error
){
	gint64 now = g_get_monotonic_time();
	Warned *entry;
	guint quiet = 0;

	g_mutex_lock(&warn_lock);
	if (warned == NULL)
		warned = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	entry = g_hash_table_lookup(warned, what);
	if (entry == NULL && g_hash_table_size(warned) < WARN_MAX_KEYS) {
		entry = g_new0(Warned, 1);
		entry->last_us = G_MININT64 / 2;
		g_hash_table_insert(warned, g_strdup(what), entry);
	}
	if (entry != NULL && now - entry->last_us < WARN_EVERY_US) {
		entry->quiet++;
		g_mutex_unlock(&warn_lock);
		g_debug("database: %s still failed after %u attempts: %s", what, attempts, error->message);
		return;
	}
	if (entry != NULL) {
		quiet = entry->quiet;
		entry->quiet = 0;
		entry->last_us = now;
	}
	g_mutex_unlock(&warn_lock);

	if (quiet > 0)
		g_warning("database: %s failed after %u attempts, each a deadlock, a serialization failure or a lock not "
			"had in time: %s (and %u more time%s in the last minute)", what, attempts, error->message, quiet,
			quiet == 1 ? "" : "s");
	else
		g_warning("database: %s failed after %u attempts, each a deadlock, a serialization failure or a lock not "
			"had in time: %s", what, attempts, error->message);
}

/*
 * Whether to run the work again after attempt @attempt (from 1) failed with
 * @error, the first having started at @started; waits first when it is.
 */
static gboolean
again(
	const gchar  *what,
	guint         attempt,
	gint64        started,
	const GError *error
){
	guint wait_ms;
	guint base;

	if (!axis_db_error_is_retryable(error))
		return FALSE;
	if (axis_db_thread_is_interrupted())
		return FALSE;
	if (attempt >= AXIS_DB_RETRY_ATTEMPTS || g_get_monotonic_time() - started >= (gint64)AXIS_DB_RETRY_BUDGET_MS * 1000) {
		warn_exhausted(what, attempt, error);
		return FALSE;
	}

	base = AXIS_DB_RETRY_WAIT_MS << (attempt - 1);
	wait_ms = (guint)g_random_int_range((gint32)(base / 2), (gint32)base + 1);
	g_debug("database: %s met %s (attempt %u of %u); trying again in %u ms", what, error->message, attempt,
		AXIS_DB_RETRY_ATTEMPTS, wait_ms);
	/* The main loop's thread never sleeps (it should not be here at all:
	 * axis_db_pool_acquire() says so in a debug build). */
	if (!g_main_context_is_owner(g_main_context_default()))
		g_usleep((gulong)wait_ms * 1000);
	return TRUE;
}

static gboolean
run(
	AxisDbConn   *self,
	const gchar  *what,
	gboolean      transaction,
	AxisDbWork    work,
	gpointer      data,
	GError      **error
){
	gint64 started = g_get_monotonic_time();
	guint attempt;

	g_return_val_if_fail(self != NULL, FALSE);
	g_return_val_if_fail(what != NULL, FALSE);
	g_return_val_if_fail(work != NULL, FALSE);
	/* With a transaction open, the failure of begin would roll back the
	 * caller's: refuse before touching it. */
	g_return_val_if_fail(!transaction || !axis_db_conn_in_transaction(self), FALSE);

	for (attempt = 1;; attempt++) {
		GError *local = NULL;
		gboolean ok;

		if (transaction)
			ok = axis_db_conn_begin(self, &local) && work(self, data, &local) &&
				axis_db_conn_commit(self, &local);
		else
			ok = work(self, data, &local);
		if (ok)
			return TRUE;
		if (transaction)
			axis_db_conn_rollback(self, NULL);
		/* Work that failed without saying why is not run again. */
		if (local == NULL)
			return FALSE;
		/* Inside a transaction of the caller's, an aborted statement
		 * aborted it: nothing can be run again there. */
		if (!transaction && axis_db_conn_in_transaction(self)) {
			g_propagate_error(error, local);
			return FALSE;
		}
		if (!again(what, attempt, started, local)) {
			g_propagate_error(error, local);
			return FALSE;
		}
		g_error_free(local);
	}
}

gboolean
axis_db_conn_transact(
	AxisDbConn   *self,
	const gchar  *what,
	AxisDbWork    work,
	gpointer      data,
	GError      **error
){
	return run(self, what, TRUE, work, data, error);
}

gboolean
axis_db_conn_retry(
	AxisDbConn   *self,
	const gchar  *what,
	AxisDbWork    work,
	gpointer      data,
	GError      **error
){
	return run(self, what, FALSE, work, data, error);
}

gboolean
axis_db_pool_transact(
	AxisDbPool   *self,
	const gchar  *what,
	AxisDbWork    work,
	gpointer      data,
	GError      **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	conn = axis_db_pool_acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_transact(conn, what, work, data, error);
	axis_db_pool_release(self, conn);
	return ok;
}

typedef struct
{
	const gchar        *sql;
	guint               n_params;
	const gchar *const *params;
	AxisDbResult      **result;
} Statement;

static gboolean
statement_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Statement *statement = data;

	if (statement->result != NULL)
		g_clear_pointer(statement->result, axis_db_result_free);
	return axis_db_conn_exec(conn, statement->sql, statement->n_params, statement->params, statement->result, error);
}

gboolean
axis_db_pool_exec_retry(
	AxisDbPool         *self,
	const gchar        *what,
	const gchar        *sql,
	guint               n_params,
	const gchar *const *params,
	AxisDbResult      **result,
	GError            **error
){
	Statement statement;
	AxisDbConn *conn;
	gboolean ok;

	if (result != NULL)
		*result = NULL;

	g_return_val_if_fail(self != NULL, FALSE);

	statement.sql = sql;
	statement.n_params = n_params;
	statement.params = params;
	statement.result = result;
	conn = axis_db_pool_acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_retry(conn, what, statement_work, &statement, error);
	axis_db_pool_release(self, conn);
	return ok;
}

/* ── Records of steps taken outside the database ────────────────── */

/* How many times in all a record whose answer was lost, and that was then
 * not found, is made. */
#define RECORD_ROUNDS 2

gboolean
axis_db_pool_check(
	AxisDbPool   *self,
	AxisDbCheck   check,
	gpointer      data,
	gboolean     *there,
	GError      **error
){
	AxisDbConn *conn;
	gboolean ok;

	*there = FALSE;

	g_return_val_if_fail(self != NULL, FALSE);
	g_return_val_if_fail(check != NULL, FALSE);

	conn = axis_db_pool_acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = check(conn, data, there, error);
	if (!ok)
		*there = FALSE;
	axis_db_pool_release(self, conn);
	return ok;
}

gboolean
axis_db_pool_record(
	AxisDbPool   *self,
	const gchar  *what,
	AxisDbWork    work,
	AxisDbCheck   check,
	gpointer      data,
	GError      **error
){
	guint round;

	g_return_val_if_fail(self != NULL, FALSE);
	g_return_val_if_fail(what != NULL, FALSE);
	g_return_val_if_fail(work != NULL, FALSE);

	for (round = 1;; round++) {
		GError *local = NULL;
		GError *look = NULL;
		gboolean there = FALSE;

		if (axis_db_pool_transact(self, what, work, data, &local))
			return TRUE;
		if (check == NULL || !axis_db_error_is_unknown_outcome(local)) {
			g_propagate_error(error, local);
			return FALSE;
		}
		/* No answer: the record may be there all the same.  It is read on
		 * a connection of its own (the one it was made on is closed). */
		if (!axis_db_pool_check(self, check, data, &there, &look)) {
			g_debug("database: %s: its answer was lost (%s), and whether it was made cannot be read now: %s", what,
				local->message, look != NULL ? look->message : "?");
			g_clear_error(&look);
			g_propagate_error(error, local);
			return FALSE;
		}
		if (there) {
			g_debug("database: %s: its answer was lost (%s), and it was made", what, local->message);
			g_error_free(local);
			return TRUE;
		}
		if (round >= RECORD_ROUNDS) {
			g_propagate_error(error, local);
			return FALSE;
		}
		g_debug("database: %s: its answer was lost (%s), and it was not made: made again", what, local->message);
		g_error_free(local);
	}
}
