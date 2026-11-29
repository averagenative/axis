/*
 * axis-db-conn.h - one pooled PostgreSQL connection
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A connection belongs to its pool (axis-db-pool.h) and is used by exactly
 * one thread between axis_db_pool_acquire() and axis_db_pool_release().
 * Every call here blocks that thread until the server answers, so never
 * use one on the main loop's thread: hand the work to a GTask or an
 * htmx-glib threaded response.
 *
 * Statements are SQL text plus parameters, sent separately with
 * PQexecParams() semantics (extended protocol, text format), so a value
 * can never change the shape of a statement.  There is deliberately no
 * function that formats SQL from a printf-style template.  An identifier
 * that has to be chosen at run time goes through
 * axis_db_quote_identifier(); values always go in as parameters.
 *
 * Every connection has these session settings: application_name=axis,
 * client_encoding=UTF8, TimeZone=UTC, idle_in_transaction_session_timeout=5min,
 * jit=off, and the pool's statement_timeout and lock_timeout (60 s and 15 s
 * unless axis_db_pool_new_full() was given others).  The lock timeout is
 * below the statement timeout, so that a statement that waits for a lock
 * fails as one that did not get it (%AXIS_DB_ERROR_LOCK_TIMEOUT, worth
 * running again) and not as one that was slow.
 *
 * A statement given no deadline of its own (every call here) is also bounded
 * on the client's side: it fails with %AXIS_DB_ERROR_TIMEOUT, and its
 * connection is closed on release, once the statement timeout it runs under
 * and the pool's answer grace (30 s) have passed without an answer, so that a
 * server that went silent without closing the connection cannot hold a
 * thread for ever (axis-db-conn.c says which timeout is followed).
 */

#ifndef AXIS_DB_CONN_H
#define AXIS_DB_CONN_H

#include <glib.h>
#include "db/axis-db-error.h"
#include "db/axis-db-result.h"

G_BEGIN_DECLS

/* The defaults of the pool's statement and lock timeouts, and the session's
 * fixed idle-in-transaction timeout. */
#define AXIS_DB_STATEMENT_TIMEOUT_MS            60000
#define AXIS_DB_LOCK_TIMEOUT_MS                 15000
#define AXIS_DB_IDLE_IN_TRANSACTION_TIMEOUT_MS  300000

/* How long a statement's answer is waited for beyond the statement timeout
 * before the client gives it up (axis_db_pool_set_answer_grace()). */
#define AXIS_DB_DEFAULT_ANSWER_GRACE_MS         30000

/* The protocol's limit on parameters per statement. */
#define AXIS_DB_MAX_PARAMS 65535

typedef struct _AxisDbConn AxisDbConn;

/**
 * AxisDbInterrupt:
 *
 * A way to call off the database work of a thread from another one.  Work
 * that must end promptly when its owner stops (a background reading at
 * shutdown) attaches one to its thread; once it is raised, every wait of
 * that thread on the database ends at once, as if its deadline had passed:
 * the wait for a pool connection, a connection attempt, a statement's
 * answer (%AXIS_DB_ERROR_TIMEOUT, %AXIS_DB_ERROR_CONNECT), and every later
 * one too, so that whatever the thread still tries fails without waiting.
 * A statement called off this way is abandoned as one that ran out of time
 * is: its connection is closed when released.  Raised is for good: an
 * interrupt is made for one owner and raised when that owner stops.
 *
 * A thread that has none attached (every thread, to begin with) waits as
 * the calls here say.
 */
typedef struct _AxisDbInterrupt AxisDbInterrupt;

AxisDbInterrupt *
axis_db_interrupt_new(void);

/* Only once no thread has it attached.  %NULL is ignored. */
void
axis_db_interrupt_free(AxisDbInterrupt *self);

/* From any thread; raising it again does nothing. */
void
axis_db_interrupt_raise(AxisDbInterrupt *self);

/* From any thread; %NULL is not raised. */
gboolean
axis_db_interrupt_is_raised(AxisDbInterrupt *self);

/* Attaches @self to the calling thread (borrowed: it must outlive the
 * attachment), instead of the one attached before; %NULL detaches.  A
 * thread of a pool detaches before it gives itself back. */
void
axis_db_interrupt_attach(AxisDbInterrupt *self);

/**
 * axis_db_conn_exec:
 * @self: a connection held by the calling thread
 * @sql: one SQL statement, using $1, $2, ... for parameters
 * @n_params: the number of entries in @params (at most %AXIS_DB_MAX_PARAMS)
 * @params: (array length=n_params) (nullable): the parameter values in text
 *   format; a %NULL entry is SQL NULL
 * @result: (out) (optional) (nullable) (transfer full): the result; pass
 *   %NULL when the rows (or the affected-row count) are not wanted
 * @error: (nullable): return location for an error
 *
 * Runs one statement.  Text containing more than one statement is refused
 * by the server.
 *
 * Fails with %AXIS_DB_ERROR_UNIQUE_VIOLATION for SQLSTATE 23505,
 * %AXIS_DB_ERROR_TIMEOUT when the server cancelled the statement (57014),
 * %AXIS_DB_ERROR_CONNECTION_LOST when the connection went away (then every
 * later call on @self fails the same way until it is released; the pool
 * replaces it), and %AXIS_DB_ERROR_QUERY otherwise.  The message is the
 * server's, with its SQLSTATE.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_db_conn_exec(
	AxisDbConn         *self,
	const gchar        *sql,
	guint               n_params,
	const gchar *const *params,
	AxisDbResult      **result,
	GError            **error
);

/**
 * axis_db_conn_begin:
 * @self: a connection held by the calling thread
 * @error: (nullable): return location for an error
 *
 * Opens a transaction.  Fails with %AXIS_DB_ERROR_QUERY, changing
 * nothing, if one is already open: there is no nesting.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_db_conn_begin(
	AxisDbConn  *self,
	GError     **error
);

/**
 * axis_db_conn_commit:
 * @self: a connection held by the calling thread
 * @error: (nullable): return location for an error
 *
 * Commits the open transaction.  If a statement in it has failed, the
 * server can only roll it back: this then rolls back and fails with
 * %AXIS_DB_ERROR_QUERY.  A commit the server refuses (for example a
 * deferred constraint) also fails, and the transaction is gone either
 * way.  Fails with %AXIS_DB_ERROR_QUERY when no transaction is open.
 *
 * Returns: %TRUE if the transaction was committed
 */
gboolean
axis_db_conn_commit(
	AxisDbConn  *self,
	GError     **error
);

/**
 * axis_db_conn_rollback:
 * @self: a connection held by the calling thread
 * @error: (nullable): return location for an error
 *
 * Rolls back the open transaction, failed or not.  Succeeds and does
 * nothing when no transaction is open, so cleanup paths can call it
 * unconditionally.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_db_conn_rollback(
	AxisDbConn  *self,
	GError     **error
);

/**
 * axis_db_conn_in_transaction:
 *
 * Returns: %TRUE if a transaction is open on @self, including one that a
 *   failed statement has aborted and that still needs a rollback
 */
gboolean
axis_db_conn_in_transaction(AxisDbConn *self);

/**
 * AxisDbWork:
 * @conn: the connection the work runs on, held by the calling thread
 * @data: as given
 * @error: (nullable): return location for an error
 *
 * Work for axis_db_conn_transact() and its kin: statements on @conn, and
 * nothing outside the database (no file, no request to another service, no
 * message to the main loop), so that running it again, from the start, is
 * the same as running it once.  What it hands back through @data it sets
 * afresh each time it runs.  It never begins, commits or rolls back.
 *
 * Returns: %TRUE when the work is done; %FALSE with @error set when it
 *   failed (the database's own error, as it came, when it was one)
 */
typedef gboolean (*AxisDbWork)(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
);

/**
 * AxisDbCheck:
 * @conn: a connection held by the calling thread (not the one the work ran
 *   on)
 * @data: as given with the work
 * @there: (out): whether what the work records is in the database now
 * @error: (nullable): return location for an error
 *
 * Reads, with statements on @conn only, whether the record a piece of work
 * makes is there: for axis_db_pool_record(), after the work's answer was
 * lost and its transaction was found committed (a second witness), and for
 * axis_db_pool_check().
 *
 * Returns: %TRUE when it could be read (*@there says what was found)
 */
typedef gboolean (*AxisDbCheck)(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
);

/* How many times in all axis_db_conn_transact() runs a piece of work, and
 * the time after the first start at which it no longer starts it again. */
#define AXIS_DB_RETRY_ATTEMPTS   3
#define AXIS_DB_RETRY_BUDGET_MS  30000

/* The wait before the second attempt: between half of this and all of it,
 * drawn at random, and twice as long before the third. */
#define AXIS_DB_RETRY_WAIT_MS    50

/**
 * axis_db_conn_transact:
 * @self: a connection held by the calling thread, with no transaction open
 * @what: what the work does, for the log ("cancelling a conversion")
 * @work: the work (#AxisDbWork says what it may do)
 * @data: passed to @work
 * @error: (nullable): return location for an error
 *
 * Runs @work in a transaction of its own and commits it.  When the
 * transaction fails with an error worth running again
 * (axis_db_error_is_retryable(): a deadlock, a serialization failure or a
 * lock not had in time), at its work or at its commit, it is rolled back,
 * the thread waits a little (%AXIS_DB_RETRY_WAIT_MS, at random, and twice
 * that the next time) and @work runs again in a new transaction: at most
 * %AXIS_DB_RETRY_ATTEMPTS times in all, and never starting later than
 * %AXIS_DB_RETRY_BUDGET_MS after the first, nor once the thread's database
 * work was called off (#AxisDbInterrupt).  Each new attempt is logged at
 * debug level; when they run out, one warning names @what, at most once a
 * minute for each @what.  Any other failure is returned at once, the
 * transaction rolled back.  The budget limits when an attempt starts, not
 * how long the call takes: each lock wait has the lock timeout, so an
 * attempt that waits on two locks can take twice that, and the call about
 * 60 s in all.
 *
 * It blocks and sleeps the calling thread: never on the main loop's.
 *
 * Returns: %TRUE when @work succeeded and its transaction committed
 */
gboolean
axis_db_conn_transact(
	AxisDbConn   *self,
	const gchar  *what,
	AxisDbWork    work,
	gpointer      data,
	GError      **error
);

/**
 * axis_db_conn_retry:
 *
 * As axis_db_conn_transact(), for @work whose statements are each atomic on
 * their own (one statement, or deletes of what is old enough) and whose run
 * after one that failed part-way is the same as one run: it runs without a
 * transaction around it (no BEGIN or COMMIT is sent), and again on the same
 * terms.  Inside a transaction of the caller's it is not run again (that
 * transaction is aborted): it fails as @work did.
 *
 * Returns: %TRUE when @work succeeded
 */
gboolean
axis_db_conn_retry(
	AxisDbConn   *self,
	const gchar  *what,
	AxisDbWork    work,
	gpointer      data,
	GError      **error
);

/**
 * axis_db_conn_note_session_lock:
 * @self: a connection held by the calling thread
 *
 * Says that a session-level lock (pg_advisory_lock() and its kin, not the
 * _xact_ forms, which end with their transaction) was taken on @self.  A
 * session's lock outlives its statements and transactions, so a pooled
 * connection that kept one would hold it for as long as it lives: until
 * axis_db_conn_unlock() has let go of every lock noted, the connection is
 * closed on release instead of going back to the pool, and the lock ends
 * with its session.
 */
void
axis_db_conn_note_session_lock(AxisDbConn *self);

/**
 * axis_db_conn_unlock:
 * @self: a connection held by the calling thread
 * @sql: the statement that lets go of the lock ("SELECT
 *   pg_advisory_unlock(...)"), which answers one boolean
 * @n_params: the number of parameters
 * @params: (array length=n_params) (nullable): the parameters
 * @error: (nullable): return location for an error
 *
 * Lets go of a session-level lock noted on @self
 * (axis_db_conn_note_session_lock()).  When the statement fails, for
 * whatever reason (the outcome of one whose answer was lost is unknown), or
 * answers that the session held no such lock, what the session holds is not
 * known: the connection is marked to be closed on release, which ends the
 * session and every lock with it.
 *
 * Returns: %TRUE when the lock was let go
 */
gboolean
axis_db_conn_unlock(
	AxisDbConn         *self,
	const gchar        *sql,
	guint               n_params,
	const gchar *const *params,
	GError            **error
);

/**
 * AxisDbTestFault:
 * @AXIS_DB_TEST_FAULT_REFUSE: the server refuses the statement with the
 *   SQLSTATE given: it is not run, and a transaction open is aborted, as by
 *   any error
 * @AXIS_DB_TEST_FAULT_LOST_BEFORE: the connection is lost before the
 *   statement is sent: nothing of it is done (the server rolls back a
 *   transaction open, and lets go of the session's locks)
 * @AXIS_DB_TEST_FAULT_LOST_AFTER: the statement runs and is answered, and
 *   the connection is lost before the answer is read: a COMMIT has
 *   committed, a statement outside a transaction is done (one inside is
 *   rolled back with its transaction), and the caller is told that the
 *   connection was lost
 *
 * For tests: how axis_db_test_fault() makes a statement fail.
 */
typedef enum
{
	AXIS_DB_TEST_FAULT_REFUSE,
	AXIS_DB_TEST_FAULT_LOST_BEFORE,
	AXIS_DB_TEST_FAULT_LOST_AFTER
} AxisDbTestFault;

/**
 * axis_db_test_fault:
 * @match: (nullable): the statements it applies to, by a part of their
 *   text ("COMMIT", "UPDATE import_recycle"); %NULL clears it
 * @skip: how many of those pass first
 * @times: how many of them fail after those
 * @fault: how they fail
 * @sqlstate: (nullable): for %AXIS_DB_TEST_FAULT_REFUSE, the SQLSTATE the
 *   server gives ("40P01"); a general error when %NULL
 *
 * For tests only.  The statements the calling thread sends whose text holds
 * @match fail as @fault says, after @skip of them passed, @times times; then
 * they pass again.  A statement of another thread is never touched.  It
 * replaces what this thread set before.
 */
void
axis_db_test_fault(
	const gchar     *match,
	guint            skip,
	guint            times,
	AxisDbTestFault  fault,
	const gchar     *sqlstate
);

/**
 * axis_db_test_fault_after:
 * @after: (nullable): a part of the text of a statement the calling thread
 *   sends first: the statements that match @match count only after it
 *
 * As axis_db_test_fault(), from the first statement that holds @after on
 * (that statement itself passes): to fail the COMMIT of one transaction
 * ("UPDATE import_recycle", then "COMMIT").
 */
void
axis_db_test_fault_after(
	const gchar     *after,
	const gchar     *match,
	guint            skip,
	guint            times,
	AxisDbTestFault  fault,
	const gchar     *sqlstate
);

/**
 * axis_db_test_fault_count:
 *
 * Returns: how many statements of the calling thread failed by
 *   axis_db_test_fault() since it was last set
 */
guint
axis_db_test_fault_count(void);

/**
 * axis_db_quote_identifier:
 * @identifier: a table, column or other name
 *
 * Quotes @identifier for use as a SQL identifier: wraps it in double
 * quotes and doubles any double quote inside, so it is always one
 * identifier, spelled exactly as given (case included).  Connections use
 * client_encoding UTF8, so this is safe for any valid UTF-8.
 *
 * Returns: (transfer full) (nullable): the quoted identifier, or %NULL if
 *   @identifier is %NULL, empty, or not valid UTF-8
 */
gchar *
axis_db_quote_identifier(const gchar *identifier);

G_END_DECLS

#endif /* AXIS_DB_CONN_H */
