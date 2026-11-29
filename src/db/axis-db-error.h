/*
 * axis-db-error.h - error domain of the database layer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * No message in this domain ever contains the database password: text
 * that comes from libpq or the server is scrubbed of it, and the database
 * URL only ever appears passed through axis_config_redact_url().
 */

#ifndef AXIS_DB_ERROR_H
#define AXIS_DB_ERROR_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_DB_ERROR (axis_db_error_quark())

/**
 * AxisDbError:
 * @AXIS_DB_ERROR_CONNECT: no working connection could be made: the URL is
 *   invalid, the server refused or could not be reached, or a connection
 *   found dead on acquire could not be re-established
 * @AXIS_DB_ERROR_TIMEOUT: a wait ran out: no connection became free within
 *   the acquire timeout, a deadline-bounded query (ping) did not finish, or
 *   the server cancelled a statement (statement_timeout, SQLSTATE 57014)
 * @AXIS_DB_ERROR_VERSION: the server is older than PostgreSQL 15
 * @AXIS_DB_ERROR_QUERY: the server rejected a statement, or the statement
 *   could not be sent
 * @AXIS_DB_ERROR_UNIQUE_VIOLATION: a statement broke a unique constraint
 *   (SQLSTATE 23505)
 * @AXIS_DB_ERROR_CONNECTION_LOST: the connection went away while the
 *   caller was using it; the pool replaces it on a later acquire
 * @AXIS_DB_ERROR_MIGRATION: the schema cannot be brought up to date: a
 *   migration failed (the message names it), or the recorded history does
 *   not match the migrations in this binary
 * @AXIS_DB_ERROR_DEADLOCK: the server broke a deadlock by failing this
 *   statement (SQLSTATE 40P01); its transaction is aborted
 * @AXIS_DB_ERROR_SERIALIZATION: the transaction could not be serialized
 *   with a concurrent one (SQLSTATE 40001); it is aborted
 * @AXIS_DB_ERROR_LOCK_TIMEOUT: a lock was not had in time: the wait ran
 *   past the session's lock_timeout, or NOWAIT found the lock taken
 *   (SQLSTATE 55P03); the transaction it was in is aborted
 *
 * The last three are the ones worth running again: the same work, in a new
 * transaction, may well succeed (axis_db_error_is_retryable(),
 * axis_db_conn_transact()).  The codes are appended, never renumbered.
 */
typedef enum
{
	AXIS_DB_ERROR_CONNECT,
	AXIS_DB_ERROR_TIMEOUT,
	AXIS_DB_ERROR_VERSION,
	AXIS_DB_ERROR_QUERY,
	AXIS_DB_ERROR_UNIQUE_VIOLATION,
	AXIS_DB_ERROR_CONNECTION_LOST,
	AXIS_DB_ERROR_MIGRATION,
	AXIS_DB_ERROR_DEADLOCK,
	AXIS_DB_ERROR_SERIALIZATION,
	AXIS_DB_ERROR_LOCK_TIMEOUT
} AxisDbError;

GQuark
axis_db_error_quark(void);

/**
 * axis_db_error_is_retryable:
 * @error: (nullable): an error
 *
 * Whether the work that failed with @error is worth running again as it
 * was, in a new transaction: a deadlock, a serialization failure or a lock
 * not had in time (%AXIS_DB_ERROR_DEADLOCK, %AXIS_DB_ERROR_SERIALIZATION,
 * %AXIS_DB_ERROR_LOCK_TIMEOUT).  Never a lost connection (a commit may have
 * happened), a statement timeout or any other failure.
 *
 * Returns: %TRUE if @error is one of those three
 */
gboolean
axis_db_error_is_retryable(const GError *error);

/**
 * axis_db_error_is_unknown_outcome:
 * @error: (nullable): an error
 *
 * Whether the statement that failed with @error may have been done all the
 * same: the connection was lost (%AXIS_DB_ERROR_CONNECTION_LOST) or no
 * answer came in time (%AXIS_DB_ERROR_TIMEOUT: the client deadline, which
 * gives up a COMMIT that may still commit; a statement the server cancelled
 * is counted too, which only costs a look).  The caller of a record that
 * must be made reads whether it is there before it repeats it or reports
 * it failed (axis_db_pool_record()).
 *
 * Returns: %TRUE if @error is one of those two
 */
gboolean
axis_db_error_is_unknown_outcome(const GError *error);

/**
 * AxisDbTrouble:
 * @AXIS_DB_TROUBLE_NONE: no error
 * @AXIS_DB_TROUBLE_REFUSED: the server, or its host, turned the connection
 *   away or ended it: nothing listens at its address (PostgreSQL is stopped
 *   or restarting), it is starting up or shutting down, it refused the
 *   password, or it has no connection slot free
 * @AXIS_DB_TROUBLE_NO_ANSWER: nothing came back in time: a connection
 *   attempt or a statement past its deadline, a connection the system gave
 *   up for want of an answer (a paused server, a host or a network that is
 *   gone, a server too busy to answer)
 * @AXIS_DB_TROUBLE_DISK_FULL: the server could not write, its disk being
 *   full (SQLSTATE 53100, or "No space left on device" in what it said)
 * @AXIS_DB_TROUBLE_FAILED: anything else: a statement the server refused
 *   for another reason, a server too old
 *
 * What an administrator is told of a database that does not work, so that
 * "refused", "no answer" and "disk full" are three things to do.
 */
typedef enum
{
	AXIS_DB_TROUBLE_NONE,
	AXIS_DB_TROUBLE_REFUSED,
	AXIS_DB_TROUBLE_NO_ANSWER,
	AXIS_DB_TROUBLE_DISK_FULL,
	AXIS_DB_TROUBLE_FAILED
} AxisDbTrouble;

/**
 * axis_db_error_trouble:
 * @error: (nullable): an error of this domain, as the pool and the
 *   connections give them
 *
 * Returns: which of the troubles above @error is
 */
AxisDbTrouble
axis_db_error_trouble(const GError *error);

G_END_DECLS

#endif /* AXIS_DB_ERROR_H */
