/*
 * axis-db-error.c - error domain of the database layer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "db/axis-db-error.h"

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
