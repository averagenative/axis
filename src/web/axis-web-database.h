/*
 * axis-web-database.h - the Database page under System: how the daemon's
 * PostgreSQL is doing
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * /admin/database, an administrator's.  Read when the page is opened, on a
 * thread of its own, by one statement bounded on the client side
 * (axis_db_pool_query_bounded(), AXIS_WEB_DATABASE_READ_MS in all), so that
 * the page answers whatever the database does:
 *
 *  - its health, in one of five words: "Answering", "Refused" (the server
 *    turned the connection away), "No answer" (nothing came back in time),
 *    "Disk full" (the server could not write: its disk is full, said by the
 *    last refusal of that kind within AXIS_WEB_DATABASE_DISK_FULL_RECENT_S,
 *    whatever it answers now) or "Failed" (another error), each with what
 *    the server said and what to do (axis_db_error_trouble());
 *  - the server: its version, the database's name and size, whether data
 *    checksums are on and the failures they found, the schema version, and
 *    what the schema check at start found, with a link to Database schema;
 *  - the pool: its size, the connections in use, idle and waited for, the
 *    waits that ran out, and the timeouts, read without the database;
 *  - the longest open transaction of the database: its session, who opened
 *    it, for how long, and what it waits on, never the text of its
 *    statement.
 *
 * Main loop only, apart from the reading's own thread.
 */

#ifndef AXIS_WEB_DATABASE_H
#define AXIS_WEB_DATABASE_H

#include <glib.h>

#include "db/axis-db-pool.h"
#include "db/axis-db-schema.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

#define AXIS_WEB_DATABASE_PATH "/admin/database"

/* The page's reading gives up after this, its connection included. */
#define AXIS_WEB_DATABASE_READ_MS 5000

/* A refusal for a full disk this recent makes the health "Disk full". */
#define AXIS_WEB_DATABASE_DISK_FULL_RECENT_S (15 * 60)

typedef struct _AxisWebDatabase AxisWebDatabase;

/**
 * axis_web_database_register:
 * @web: the shell
 * @pool: the daemon's pool; it must outlive axis_web_database_stop()
 * @schema: (nullable): what the schema check at start found; it must
 *   outlive @web's requests; %NULL: no check was made
 *
 * Registers the page.  The navigation's System tab lists it (the shell's
 * own entry, axis-web-page.c).
 *
 * Returns: (transfer none): the page's state, freed with @web
 */
AxisWebDatabase *
axis_web_database_register(
	AxisWeb                  *web,
	AxisDbPool               *pool,
	const AxisDbSchemaReport *schema
);

/* Waits for the readings in flight and delivers their pages (main loop,
 * after the server stopped, before the pool goes). */
void
axis_web_database_stop(AxisWebDatabase *self);

/* For tests: the reading's bound instead of AXIS_WEB_DATABASE_READ_MS. */
void
axis_web_database_set_read_timeout(
	AxisWebDatabase *self,
	guint            timeout_ms
);

G_END_DECLS

#endif /* AXIS_WEB_DATABASE_H */
