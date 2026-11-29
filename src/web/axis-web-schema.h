/*
 * axis-web-schema.h - what the schema check at start found, for an
 * administrator: the page /admin/schema and its notice
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The check runs once, at start (db/axis-db-schema.h); its report does not
 * change while the daemon runs.  When it found a difference, or could not be
 * made, "Needs attention" carries a notice ("Not working" while it holds
 * readiness back, "Worth a look" otherwise) that links to the page, which
 * lists each difference, what Axis left alone, and what to do.  The page is
 * an administrator's and is not in the navigation: the notice leads to it.
 */

#ifndef AXIS_WEB_SCHEMA_H
#define AXIS_WEB_SCHEMA_H

#include <glib.h>

#include "db/axis-db-schema.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

#define AXIS_WEB_SCHEMA_PATH "/admin/schema"

/**
 * axis_web_schema_register:
 * @web: the shell
 * @report: (nullable): what the check found; it must outlive @web's
 *   requests and axis_web_stop(); %NULL: no check was made (the page says
 *   so, and there is no notice)
 * @started_s: when the daemon started (seconds since 1970): the notice's
 *   newest, so that a dismissal of it lasts until the next start
 *
 * Registers the page and the notice's source (a source of no module: it
 * reads no database).
 */
void
axis_web_schema_register(
	AxisWeb                  *web,
	const AxisDbSchemaReport *report,
	gint64                    started_s
);

G_END_DECLS

#endif /* AXIS_WEB_SCHEMA_H */
