/*
 * axis-db-error.c - error domain of the database layer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "db/axis-db-error.h"
#include "db/axis-db-private.h"

#include <string.h>

G_DEFINE_QUARK(axis-db-error-quark, axis_db_error)

gboolean
axis_db_error_is_retryable(const GError *error)
{
	return error != NULL && error->domain == AXIS_DB_ERROR &&
	       (error->code == AXIS_DB_ERROR_DEADLOCK || error->code == AXIS_DB_ERROR_SERIALIZATION ||
	        error->code == AXIS_DB_ERROR_LOCK_TIMEOUT);
}

gboolean
axis_db_error_is_unknown_outcome(const GError *error)
{
	return error != NULL && error->domain == AXIS_DB_ERROR &&
	       (error->code == AXIS_DB_ERROR_CONNECTION_LOST || error->code == AXIS_DB_ERROR_TIMEOUT);
}

AxisDbTrouble
axis_db_error_trouble(const GError *error)
{
	if (error == NULL)
		return AXIS_DB_TROUBLE_NONE;
	if (error->domain != AXIS_DB_ERROR)
		return AXIS_DB_TROUBLE_FAILED;
	/* Whichever way it came: what the server said of it is the cause. */
	if (strstr(error->message, "[SQLSTATE " AXIS_DB_DISK_FULL_STATE "]") != NULL ||
	    strstr(error->message, AXIS_DB_DISK_FULL_TEXT) != NULL)
		return AXIS_DB_TROUBLE_DISK_FULL;

	switch (error->code) {
	case AXIS_DB_ERROR_TIMEOUT:
		return AXIS_DB_TROUBLE_NO_ANSWER;
	case AXIS_DB_ERROR_CONNECT:
		/* The pool's own deadline (axis-db-pool.c), or libpq's. */
		if (strstr(error->message, AXIS_DB_NO_ANSWER_WITHIN) != NULL ||
		    strstr(error->message, "timeout expired") != NULL)
			return AXIS_DB_TROUBLE_NO_ANSWER;
		return AXIS_DB_TROUBLE_REFUSED;
	case AXIS_DB_ERROR_CONNECTION_LOST:
		/* The system gave the connection up (keep-alives, the user
		 * timeout): nothing answered. */
		if (strstr(error->message, "timed out") != NULL)
			return AXIS_DB_TROUBLE_NO_ANSWER;
		return AXIS_DB_TROUBLE_REFUSED;
	default:
		return AXIS_DB_TROUBLE_FAILED;
	}
}
