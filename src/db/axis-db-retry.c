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
 * for failed: what became of its transaction is read on another connection
 * first (axis_db_pool_record()).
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

/* The waits between two looks at a transaction still in progress: the
 * first, doubled each time up to the last. */
#define OUTCOME_WAIT_FIRST_MS 10
#define OUTCOME_WAIT_LAST_MS  500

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

/* A record's work, and the id of the transaction it ran in the last time
 * (read inside it, before the work; NULL when that transaction was lost
 * before its id was read, so before its COMMIT was sent). */
typedef struct
{
	AxisDbWork  work;
	gpointer    data;
	gchar      *xid;
} Recorded;

static gboolean
recorded_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	Recorded *r = data;
	const gchar *xid;

	g_clear_pointer(&r->xid, g_free);
	if (!axis_db_conn_exec(conn, "SELECT pg_current_xact_id()::text", 0, NULL, &result, error))
		return FALSE;
	xid = axis_db_result_get_n_rows(result) == 1 ? axis_db_result_get_text(result, 0, 0) : NULL;
	if (xid == NULL || xid[0] == '\0') {
		g_set_error_literal(error, AXIS_DB_ERROR, AXIS_DB_ERROR_QUERY, "the transaction's id cannot be read");
		return FALSE;
	}
	r->xid = g_strdup(xid);
	return r->work(conn, r->data, error);
}

typedef enum
{
	OUTCOME_COMMITTED,
	OUTCOME_ABORTED,
	OUTCOME_UNKNOWN
} Outcome;

/*
 * What became of transaction @xid, read on @conn with pg_xact_status(),
 * which tells it exactly: committed (and visible to every transaction that
 * starts now), aborted (rolled back, or ended by a crash), or in progress.
 * One in progress (a COMMIT the server is still making, for example while
 * it waits for a synchronous standby; a session whose client has gone and
 * that the server has not yet ended) is looked at again, after short waits,
 * until the pool's answer grace has passed (never on the main loop's
 * thread, nor once the thread's database work is called off): then it is
 * unknown.  So is one older than the server keeps the outcome of (NULL;
 * seconds after the transaction, it is not).  FALSE with @error when it
 * cannot be read (an id the server has not given, "in the future", is an
 * error: a server that took over from another without this transaction).
 */
static gboolean
outcome_of(
	AxisDbPool   *self,
	AxisDbConn   *conn,
	const gchar  *xid,
	Outcome      *outcome,
	GError      **error
){
	gint64 until = g_get_monotonic_time() + (gint64)axis_db_pool_get_answer_grace(self) * 1000;
	guint wait_ms = OUTCOME_WAIT_FIRST_MS;
	const gchar *params[1];

	*outcome = OUTCOME_UNKNOWN;
	params[0] = xid;
	for (;;) {
		g_autoptr(AxisDbResult) result = NULL;
		const gchar *status;
		gint64 now;

		if (!axis_db_conn_exec(conn, "SELECT pg_xact_status($1::xid8)", 1, params, &result, error))
			return FALSE;
		status = axis_db_result_get_n_rows(result) == 1 ? axis_db_result_get_text(result, 0, 0) : NULL;
		if (g_strcmp0(status, "committed") == 0) {
			*outcome = OUTCOME_COMMITTED;
			return TRUE;
		}
		if (g_strcmp0(status, "aborted") == 0) {
			*outcome = OUTCOME_ABORTED;
			return TRUE;
		}
		if (g_strcmp0(status, "in progress") != 0)
			return TRUE;
		now = g_get_monotonic_time();
		if (now >= until || axis_db_thread_is_interrupted() || g_main_context_is_owner(g_main_context_default()))
			return TRUE;
		g_usleep((gulong)MIN((gint64)wait_ms * 1000, until - now));
		wait_ms = MIN(wait_ms * 2, OUTCOME_WAIT_LAST_MS);
	}
}

/*
 * Whether the record of @r, whose answer was lost, is there: read on a
 * connection of its own (the one it was made on is closed).  A transaction
 * lost before its id was read never sent its COMMIT: not there.  Otherwise
 * its outcome decides; a committed one is there when @check (nullable) also
 * finds the record, a second witness for a server that took over from
 * another and may have given the lost transaction's id to a new one.  FALSE
 * with @error when it cannot be told (not read, or the transaction still in
 * progress after the wait): then it is never taken for made, nor made
 * again.
 */
static gboolean
recorded_there(
	AxisDbPool      *self,
	const Recorded  *r,
	AxisDbCheck      check,
	gpointer         data,
	gboolean        *there,
	GError         **error
){
	AxisDbConn *conn;
	Outcome outcome = OUTCOME_UNKNOWN;
	gboolean ok;

	*there = FALSE;
	if (r->xid == NULL)
		return TRUE;
	conn = axis_db_pool_acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = outcome_of(self, conn, r->xid, &outcome, error);
	if (ok && outcome == OUTCOME_UNKNOWN) {
		g_set_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_TIMEOUT, "its transaction (%s) was still in progress after "
			"%u ms, or is too old to be known", r->xid, axis_db_pool_get_answer_grace(self));
		ok = FALSE;
	}
	if (ok && outcome == OUTCOME_COMMITTED) {
		*there = TRUE;
		if (check != NULL && !check(conn, data, there, error))
			ok = FALSE;
	}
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
	Recorded r;
	guint round;

	g_return_val_if_fail(self != NULL, FALSE);
	g_return_val_if_fail(what != NULL, FALSE);
	g_return_val_if_fail(work != NULL, FALSE);

	r.work = work;
	r.data = data;
	r.xid = NULL;
	for (round = 1;; round++) {
		GError *local = NULL;
		GError *look = NULL;
		gboolean there = FALSE;

		g_clear_pointer(&r.xid, g_free);
		if (axis_db_pool_transact(self, what, recorded_work, &r, &local)) {
			g_free(r.xid);
			return TRUE;
		}
		if (!axis_db_error_is_unknown_outcome(local)) {
			g_free(r.xid);
			g_propagate_error(error, local);
			return FALSE;
		}
		/* No answer: the record may be there all the same. */
		if (!recorded_there(self, &r, check, data, &there, &look)) {
			g_debug("database: %s: its answer was lost (%s), and whether it was made cannot be told now: %s", what,
				local->message, look != NULL ? look->message : "?");
			g_clear_error(&look);
			g_free(r.xid);
			g_propagate_error(error, local);
			return FALSE;
		}
		if (there) {
			g_debug("database: %s: its answer was lost (%s), and it was made", what, local->message);
			g_error_free(local);
			g_free(r.xid);
			return TRUE;
		}
		if (round >= RECORD_ROUNDS) {
			g_free(r.xid);
			g_propagate_error(error, local);
			return FALSE;
		}
		g_debug("database: %s: its answer was lost (%s), and it was not made: made again", what, local->message);
		g_error_free(local);
	}
}
